#!/bin/sh
set -eu

TARGET="$1"

release_version=${ARDOR_RELEASE_VERSION:-0.0.0}
release_commit=${ARDOR_RELEASE_COMMIT:-unknown}
cat > "${TARGET}/etc/ardor-release.json" <<EOF
{
  "version": "${release_version}",
  "commit": "${release_commit}"
}
EOF
chmod 0644 "${TARGET}/etc/ardor-release.json"

# The Ed25519 public key is not secret. Release images provide it as base64;
# local development images without a configured key keep OTA disabled.
if [ -n "${ARDOR_UPDATE_PUBLIC_KEY_BASE64:-}" ]; then
    printf '%s\n' "${ARDOR_UPDATE_PUBLIC_KEY_BASE64}" > "${TARGET}/etc/ardor-update.pub"
    chmod 0644 "${TARGET}/etc/ardor-update.pub"
else
    rm -f "${TARGET}/etc/ardor-update.pub"
fi

# Never bake static SSH host keys into the read-only rootfs; S49ssh-host-keys
# generates unique per-device keys under /opt/ardor-pedal/system/ssh on first boot.
rm -f "${TARGET}/etc/ssh"/ssh_host_*_key*

# Drop the framebuffer console getty. The DSI panel is owned by the LVGL UI;
# a login prompt on tty1 just overdraws the app (and reappears on logout).
# Serial getty (ttyAMA0) stays for debugging. Boot text on tty1 is unaffected.
INITTAB="${TARGET}/etc/inittab"
[ -f "${INITTAB}" ] && sed -i '/^tty1::/d' "${INITTAB}"
