CFLAGS += -O2 -Wall -Wextra -Werror
TEST_PROGS := bpf_compat

all: $(TEST_PROGS)

include ../lib.mk

bpf_compat: bpf_compat.c ../../../../include/uapi/linux/bpf.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

run_tests: all

# Propagate failures and kselftest's skip status instead of masking them.
override define RUN_TESTS
	./bpf_compat
endef

clean:
	$(RM) $(TEST_PROGS)
