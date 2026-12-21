#!/bin/sh
set -eu

usage() {
  cat <<'EOF'
Usage:
  scripts/boot-timing-report.sh <pi-host-or-ip>

Environment:
  ARDOR_SSH_USER   SSH user on the pedal. Default: root
  ARDOR_SSH_OPTS   Extra options passed to ssh.
EOF
}

case "${1:-}" in
  -h|--help)
    usage
    exit 0
    ;;
esac

host="${1:-${ARDOR_PI_HOST:-}}"
[ -n "$host" ] || {
  usage >&2
  exit 2
}

ssh_user="${ARDOR_SSH_USER:-root}"
ssh_opts="${ARDOR_SSH_OPTS:-}"

# shellcheck disable=SC2086
ssh $ssh_opts "$ssh_user@$host" 'sh -s' <<'REMOTE'
set -eu
echo "=== Ardor boot timeline (/run/ardor-boot-timing.log) ==="
if [ -r /run/ardor-boot-timing.log ]; then
  awk '
    NR == 1 { prev = $1; first = $1 }
    {
      t = $1 + 0.0
      dt = t - prev
      prev = t
      label = $2
      for (i = 3; i <= NF; i++) label = label " " $i
      printf "  %7.2fs  (+%6.2fs)  %s\n", t, dt, label
    }
  ' /run/ardor-boot-timing.log
else
  echo "  (no /run/ardor-boot-timing.log found)"
fi

echo ""
echo "=== Key kernel boot milestones (dmesg) ==="
dmesg | grep -E "Run /sbin/init|EXT4-fs|vc4|ili9881|goodix|da7212|brcmfmac|mmcblk0" | head -n 30 || true
REMOTE
