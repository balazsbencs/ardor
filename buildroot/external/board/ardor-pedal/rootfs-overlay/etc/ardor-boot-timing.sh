# Lightweight boot-timeline logger sourced by init scripts.
# Writes monotonic uptime seconds from /proc/uptime into tmpfs without forks.
ARDOR_BOOT_TIMING_LOG="${ARDOR_BOOT_TIMING_LOG:-/run/ardor-boot-timing.log}"

ardor_boot_mark() {
  [ -d /run ] || return 0
  read -r _ardor_boot_up _ardor_boot_idle < /proc/uptime 2>/dev/null || return 0
  printf '%s %s\n' "$_ardor_boot_up" "$*" >> "$ARDOR_BOOT_TIMING_LOG" 2>/dev/null || true
}
