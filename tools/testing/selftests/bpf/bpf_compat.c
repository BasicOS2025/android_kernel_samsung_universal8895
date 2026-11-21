/* SPDX-License-Identifier: GPL-2.0 */
/* Run on the target kernel as root; this does not certify Android support. */
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

/* Use this tree's UAPI, even when building on a newer Linux host. */
#include "../../../../include/uapi/linux/bpf.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

_Static_assert(offsetof(struct bpf_map_info, netns_dev) == 48,
	       "bpf_map_info must have the same layout for 32/64-bit callers");
_Static_assert(offsetof(struct bpf_map_info, btf_id) == 64,
	       "bpf_map_info BTF offset must match Linux UAPI");
_Static_assert(offsetof(struct bpf_prog_info, map_ids) == 56,
	       "bpf_prog_info map_ids offset must match Linux UAPI");

static unsigned int tests, failures;

static int has_sys_admin(void)
{
	FILE *status = fopen("/proc/self/status", "r");
	char line[256];
	unsigned long long caps;
	int allowed = 0;

	if (!status)
		return 0;
	while (fgets(line, sizeof(line), status)) {
		if (sscanf(line, "CapEff: %llx", &caps) == 1) {
			allowed = !!(caps & (1ULL << 21)); /* CAP_SYS_ADMIN */
			break;
		}
	}
	fclose(status);
	return allowed;
}

static void check(int ok, const char *name)
{
	printf("%s %u - %s\n", ok ? "ok" : "not ok", ++tests, name);
	if (!ok) {
		printf("# errno=%d (%s)\n", errno, strerror(errno));
		failures++;
	}
}

static int bpf_call(enum bpf_cmd cmd, union bpf_attr *attr)
{
	return syscall(__NR_bpf, cmd, attr, sizeof(*attr));
}

static int get_info(int fd, void *info, unsigned int len)
{
	union bpf_attr attr = {};

	attr.info.bpf_fd = fd;
	attr.info.info_len = len;
	attr.info.info = (uintptr_t)info;
	return bpf_call(BPF_OBJ_GET_INFO_BY_FD, &attr);
}

static int create_map(enum bpf_map_type type)
{
	union bpf_attr attr = {};

	attr.map_type = type;
	attr.key_size = 4;
	attr.value_size = 8;
	attr.max_entries = 4;
	if (type == BPF_MAP_TYPE_LPM_TRIE) {
		attr.key_size = 8;
		attr.map_flags = BPF_F_NO_PREALLOC;
	}
	return bpf_call(BPF_MAP_CREATE, &attr);
}

static void test_map(int fd)
{
	union bpf_attr attr = {};
	struct bpf_map_info info = {};
	uint32_t key = 1;
	uint64_t value = 0x8895, result = 0;

	attr.map_fd = fd;
	attr.key = (uintptr_t)&key;
	attr.value = (uintptr_t)&value;
	check(!bpf_call(BPF_MAP_UPDATE_ELEM, &attr), "hash map update");
	attr.value = (uintptr_t)&result;
	check(!bpf_call(BPF_MAP_LOOKUP_ELEM, &attr) && result == value,
	      "hash map lookup returns stored value");
	check(!get_info(fd, &info, sizeof(info)) &&
	      info.type == BPF_MAP_TYPE_HASH && info.key_size == 4 &&
	      info.value_size == 8 && info.max_entries == 4,
	      "map metadata matches creation attributes");
	attr.value = 0;
	check(!bpf_call(BPF_MAP_DELETE_ELEM, &attr), "hash map delete");
}

static void test_program(void)
{
	const struct bpf_insn insns[] = {
		{ .code = BPF_ALU64 | BPF_MOV | BPF_K,
		  .dst_reg = BPF_REG_0, .imm = 1 },
		{ .code = BPF_JMP | BPF_EXIT },
	};
	const char license[] = "GPL";
	char log[16384] = {};
	union bpf_attr attr = {};
	struct bpf_prog_info info = {};
	struct {
		struct bpf_insn insns[2];
		unsigned char guard[128];
	} output;
	unsigned char short_info[sizeof(info)];
	FILE *jit_setting;
	void *unreadable;
	size_t i;
	int fd, ret, saved_errno, jit_enabled;

	attr.prog_type = BPF_PROG_TYPE_SOCKET_FILTER;
	attr.insn_cnt = ARRAY_SIZE(insns);
	attr.insns = (uintptr_t)insns;
	attr.license = (uintptr_t)license;
	attr.log_buf = (uintptr_t)log;
	attr.log_size = sizeof(log);
	attr.log_level = 1;
	fd = bpf_call(BPF_PROG_LOAD, &attr);
	check(fd >= 0, "socket filter program load");
	if (fd < 0) {
		printf("# verifier: %s\n", log);
		return;
	}

	ret = get_info(fd, &info, sizeof(info));
	check(!ret && info.type == BPF_PROG_TYPE_SOCKET_FILTER && info.id,
	      "program metadata contains type and id");
	check(!ret && info.xlated_prog_len == sizeof(insns),
	      "translated length excludes the kernel program header");
	jit_setting = fopen("/proc/sys/net/core/bpf_jit_enable", "r");
	if (jit_setting) {
		if (fscanf(jit_setting, "%d", &jit_enabled) == 1)
			check(!ret && (jit_enabled ? info.jited_prog_len > 0 :
					info.jited_prog_len == 0),
			      "JIT length matches interpreter or JIT mode");
		fclose(jit_setting);
	}

	memset(&output, 0xa5, sizeof(output));
	memset(&info, 0, sizeof(info));
	info.xlated_prog_insns = (uintptr_t)&output;
	info.xlated_prog_len = sizeof(output);
	ret = get_info(fd, &info, sizeof(info));
	for (i = 0; i < sizeof(output.guard); i++)
		if (output.guard[i] != 0xa5)
			break;
	check(!ret && info.xlated_prog_len == sizeof(insns) &&
	      i == sizeof(output.guard),
	      "instruction copy respects actual bytecode length");

	/* A short output must leave the bytes beyond info_len untouched. */
	memset(short_info, 0xa5, sizeof(short_info));
	ret = get_info(fd, short_info, sizeof(__u32));
	for (i = sizeof(__u32); i < sizeof(short_info); i++)
		if (short_info[i] != 0xa5)
			break;
	check(!ret && i == sizeof(short_info),
	      "short info buffer respects info_len");

	unreadable = mmap(NULL, 4096, PROT_NONE,
			  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	check(unreadable != MAP_FAILED, "allocate unreadable info buffer");
	if (unreadable != MAP_FAILED) {
		/* Stay within the known size to avoid the tail check. */
		errno = 0;
		ret = get_info(fd, unreadable, sizeof(info));
		saved_errno = errno;
		check(ret == -1 && saved_errno == EFAULT,
		      "unreadable program info returns EFAULT");
		munmap(unreadable, 4096);
	}
	close(fd);
}

int main(void)
{
	const struct rlimit unlimited = { RLIM_INFINITY, RLIM_INFINITY };
	const enum bpf_map_type types[] = {
		BPF_MAP_TYPE_ARRAY, BPF_MAP_TYPE_PERCPU_HASH,
		BPF_MAP_TYPE_LRU_HASH, BPF_MAP_TYPE_LPM_TRIE,
	};
	static const char * const names[] = {
		"array map create", "percpu hash map create",
		"LRU hash map create", "LPM trie map create",
	};
	size_t i;
	int fd;

	printf("TAP version 13\n");
	if (!has_sys_admin()) {
		printf("1..0 # SKIP target tests require CAP_SYS_ADMIN\n");
		return 4;
	}
	if (setrlimit(RLIMIT_MEMLOCK, &unlimited))
		printf("# unable to raise memlock limit: %s\n",
		       strerror(errno));
	fd = create_map(BPF_MAP_TYPE_HASH);
	if (fd < 0 && (errno == EPERM || errno == EACCES || errno == ENOSYS)) {
		printf("1..0 # SKIP BPF unavailable or denied on this kernel\n");
		return 4;
	}
	check(fd >= 0, "hash map create");
	if (fd >= 0) {
		test_map(fd);
		close(fd);
	}
	for (i = 0; i < ARRAY_SIZE(types); i++) {
		fd = create_map(types[i]);
		check(fd >= 0, names[i]);
		if (fd >= 0)
			close(fd);
	}
	test_program();
	printf("1..%u\n", tests);
	return failures ? 1 : 0;
}
