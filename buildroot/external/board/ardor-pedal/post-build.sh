#!/bin/sh
set -eu

TARGET="$1"

# Ship the same audio overlays in the rootfs for detection and on the boot
# partition for a config.txt override.
BOARD_DIR="$(dirname "$0")"
AUDIO_OVERLAYS="${TARGET}/usr/share/ardor-pedal/overlays"
KDIR="${BUILD_DIR}/linux-custom"
OVL_SRC="${KDIR}/arch/arm/boot/dts/overlays"
mkdir -p "$AUDIO_OVERLAYS"
dtc -@ -I dts -O dtb -o "$AUDIO_OVERLAYS/ardor-tac5212.dtbo" \
    "$BOARD_DIR/ardor-tac5212.dts"
cpp -nostdinc -I "$KDIR/include" -I "$OVL_SRC" \
    -I "$KDIR/arch/arm/boot/dts" -undef -D__DTS__ \
    -x assembler-with-cpp "$OVL_SRC/rpi-codeczero-overlay.dts" \
    > "$BUILD_DIR/ardor-rpi-codeczero.dts"
dtc -@ -I dts -O dtb -o "$AUDIO_OVERLAYS/rpi-codeczero.dtbo" \
    "$BUILD_DIR/ardor-rpi-codeczero.dts"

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

# Avoid blocking boot for up to 15 seconds when Ethernet is unplugged. Keep
# loopback synchronous so 127.0.0.1 is ready for local IPC, and bring up the
# remaining interfaces (eth0 DHCP) in the background.
INTERFACES="${TARGET}/etc/network/interfaces"
if [ -f "${INTERFACES}" ]; then
    sed -i '/^[[:space:]]*wait-delay[[:space:]]/d' "${INTERFACES}"
fi
if [ -f "${TARGET}/etc/init.d/S40network" ]; then
    cat > "${TARGET}/etc/init.d/S40network" <<'EOF'
#!/bin/sh

if [ -r /etc/ardor-boot-timing.sh ]; then
  . /etc/ardor-boot-timing.sh
else
  ardor_boot_mark() { :; }
fi

case "$1" in
  start)
    ardor_boot_mark network-start
    printf "Starting network: "
    mkdir -p /run/network
    /sbin/ifup lo
    ardor_boot_mark network-lo-ready
    (
      /sbin/ifup -a >/dev/null 2>&1
      ardor_boot_mark network-all-ready
    ) &
    echo "OK"
    ;;
  stop)
    printf "Stopping network: "
    /sbin/ifdown -a
    [ $? = 0 ] && echo "OK" || echo "FAIL"
    ;;
  restart|reload)
    "$0" stop
    "$0" start
    ;;
  *)
    echo "Usage: $0 {start|stop|restart}"
    exit 1
    ;;
esac
EOF
    chmod 0755 "${TARGET}/etc/init.d/S40network"
fi
