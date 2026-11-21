#!/bin/sh
# Run with: adb shell sh /sdcard/collect-8895-boot-logs.sh
# Read existing crash records in recovery; do not flash or change partitions.
set -u
output=${1:-/sdcard/8895-boot-logs-$(date +%Y%m%d-%H%M%S)}
umask 077
mkdir -p "$output" || exit 1

uname -a > "$output/recovery-uname.txt" 2>&1
cat /proc/version > "$output/recovery-version.txt" 2>&1
cat /proc/cmdline > "$output/recovery-cmdline.txt" 2>&1
dmesg > "$output/recovery-dmesg.txt" 2>&1
cat /proc/last_kmsg > "$output/last_kmsg.txt" 2>&1
ls -la /sys/fs/pstore > "$output/pstore-list.txt" 2>&1
mkdir -p "$output/pstore"
for record in /sys/fs/pstore/*; do
    [ -f "$record" ] || continue
    cp "$record" "$output/pstore/" 2>> "$output/copy-errors.txt"
done
if command -v logcat >/dev/null 2>&1; then
    logcat -b all -d > "$output/recovery-logcat.txt" 2>&1
fi
cat > "$output/README.txt" <<'EOF'
Collected in recovery. Files prefixed recovery- describe the running recovery,
not necessarily the failed Android boot. pstore and last_kmsg may contain the
previous boot's crash, if firmware/kernel preserved it. Missing or empty files
do not prove that eBPF or the kernel caused the failure. No partitions changed.
EOF
printf 'Saved existing boot records to %s\n' "$output"
