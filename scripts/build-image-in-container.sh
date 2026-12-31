#!/bin/sh
set -eu

die() {
  echo "build-image-in-container: $*" >&2
  exit 1
}

require_config() {
  grep -Fqx "$1" .config || die "required Buildroot config missing: $1"
}

require_file() {
  [ -s "$1" ] || die "required build artifact missing or empty: $1"
}

require_executable() {
  [ -x "$1" ] || die "required executable missing: $1"
}

version_file=/ardor/buildroot/buildroot-version.env
[ -f "$version_file" ] || die "missing version manifest: $version_file"
# shellcheck disable=SC1090
. "$version_file"
: "${BUILDROOT_VERSION:?BUILDROOT_VERSION is required}"
: "${BUILDROOT_SOURCE_URL:?BUILDROOT_SOURCE_URL is required}"
: "${BUILDROOT_SOURCE_SHA256:?BUILDROOT_SOURCE_SHA256 is required}"
: "${ARDOR_BUILD_JOBS:?ARDOR_BUILD_JOBS is required}"

base_only=${ARDOR_BUILD_BASE_ONLY:-0}
case "$base_only" in
  0)
    : "${ARDOR_HOST_UID:?ARDOR_HOST_UID is required}"
    : "${ARDOR_HOST_GID:?ARDOR_HOST_GID is required}"
    : "${ARDOR_STAGING_IMAGE:?ARDOR_STAGING_IMAGE is required}"
    ;;
  1|toolchain) ;;
  *) die "unknown Buildroot build mode: $base_only" ;;
esac

cleanup_cache_ownership() {
  if [ -n "${ARDOR_FETCHCONTENT_BASE_DIR:-}" ] && [ -d "$ARDOR_FETCHCONTENT_BASE_DIR" ]; then
    find "$ARDOR_FETCHCONTENT_BASE_DIR" -mindepth 1 -maxdepth 1 \
      \( -name '*-build' -o -name '*-subbuild' \) \
      -exec rm -rf {} + 2>/dev/null || true
  fi
  if [ -n "${ARDOR_HOST_UID:-}" ] && [ -n "${ARDOR_HOST_GID:-}" ] && [ -d /ardor-cache ]; then
    chown -R "$ARDOR_HOST_UID:$ARDOR_HOST_GID" /ardor-cache 2>/dev/null || true
  fi
}
trap cleanup_cache_ownership EXIT

if [ -n "${ARDOR_BUILDROOT_DL_DIR:-}" ]; then
  mkdir -p "$ARDOR_BUILDROOT_DL_DIR"
  export BR2_DL_DIR="$ARDOR_BUILDROOT_DL_DIR"
fi

builder_packages="build-essential bc bzip2 ca-certificates ccache cmake cpio curl device-tree-compiler dosfstools e2fsprogs file git genimage gzip libelf-dev libssl-dev mtools openssh-client patch perl pkg-config python3 python3-dev rsync sed unzip wget xz-utils"
deps_marker=/etc/ardor-builder-deps
if [ ! -f "$deps_marker" ] || [ "$(cat "$deps_marker")" != "$builder_packages" ]; then
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq
  # shellcheck disable=SC2086
  apt-get install -y -qq $builder_packages > /dev/null
  if [ "$base_only" != "0" ]; then
    rm -rf /var/lib/apt/lists/*
  fi
  printf '%s\n' "$builder_packages" > "$deps_marker"
fi

# Some Docker/network paths accept GitHub's HTTP/2 ref advertisement but reject
# the following upload-pack POST with a misleading 401 for public repositories.
# HTTP/1.1 avoids that broken intermediary behavior for CMake FetchContent.
git config --global http.version HTTP/1.1
git config --global url."https://github.com/eigen-mirror/eigen.git".insteadOf https://gitlab.com/libeigen/eigen
# Host-mounted FetchContent caches in CI are owned by the runner user while the
# container runs as root.
git config --global --add safe.directory '*'

marker=/buildroot/.ardor-buildroot-version
if [ ! -f /buildroot/Makefile ]; then
  unexpected=$(find /buildroot -mindepth 1 -maxdepth 1 \
    ! -name lost+found -print -quit)
  [ -z "$unexpected" ] ||
    die "Buildroot volume is non-empty but has no Buildroot Makefile: $unexpected"

  archive=/tmp/buildroot.tar.xz
  rm -f "$archive"
  curl -fsSLo "$archive" "$BUILDROOT_SOURCE_URL"
  echo "$BUILDROOT_SOURCE_SHA256  $archive" | sha256sum -c -
  tar -xJf "$archive" --strip-components=1 -C /buildroot
  rm -f "$archive"
  printf '%s\n' "$BUILDROOT_VERSION" > "$marker"
fi

[ -f "$marker" ] ||
  die "existing volume was not initialized by scripts/build-image.sh"
[ "$(cat "$marker")" = "$BUILDROOT_VERSION" ] ||
  die "volume marker $(cat "$marker") does not match $BUILDROOT_VERSION"

actual_version=$(sed -n 's/^export BR2_VERSION := //p' /buildroot/Makefile)
[ "$actual_version" = "$BUILDROOT_VERSION" ] ||
  die "Buildroot source is $actual_version, expected $BUILDROOT_VERSION"

ARDOR_ENABLE_RUST_NAM="${ARDOR_ENABLE_RUST_NAM:-ON}"
export ARDOR_ENABLE_RUST_NAM
if [ "$ARDOR_ENABLE_RUST_NAM" = "ON" ]; then
  rust_bin_dir=/buildroot/.rust/cargo/bin
  export RUSTUP_HOME=/buildroot/.rust/rustup
  export PATH="$rust_bin_dir:$PATH"
  if [ ! -x "$rust_bin_dir/cargo" ]; then
    mkdir -p /buildroot/.rust/cargo "$RUSTUP_HOME"
    curl --proto '=https' --tlsv1.2 -fsSL https://sh.rustup.rs | \
      CARGO_HOME=/buildroot/.rust/cargo \
      sh -s -- -y --profile minimal --default-toolchain stable --target aarch64-unknown-linux-gnu
  elif ! CARGO_HOME=/buildroot/.rust/cargo rustup target list --installed | grep -qx aarch64-unknown-linux-gnu; then
    CARGO_HOME=/buildroot/.rust/cargo rustup target add aarch64-unknown-linux-gnu >/dev/null
  fi
  if [ -n "${ARDOR_CARGO_CACHE_DIR:-}" ]; then
    mkdir -p "$ARDOR_CARGO_CACHE_DIR"
    export CARGO_HOME="$ARDOR_CARGO_CACHE_DIR"
  else
    export CARGO_HOME=/buildroot/.rust/cargo
  fi
  export ARDOR_RUST_TARGET_DIR="${ARDOR_RUST_TARGET_DIR:-/buildroot/.rust/target}"
  mkdir -p "$ARDOR_RUST_TARGET_DIR"
fi

external=/ardor/buildroot/external
generator="$external/board/ardor-pedal/setup-defconfig.sh"
"$generator" --check "$external"

make raspberrypi4_ardor_pedal_defconfig BR2_EXTERNAL="$external"

require_config 'BR2_aarch64=y'
require_config 'BR2_cortex_a72=y'
require_config 'BR2_KERNEL_HEADERS_AS_KERNEL=y'
require_config 'BR2_PACKAGE_HOST_LINUX_HEADERS_CUSTOM_6_12=y'
require_config 'BR2_DOWNLOAD_FORCE_CHECK_HASHES=y'
require_config 'BR2_PACKAGE_HOST_GO_TARGET_ARCH_SUPPORTS=y'
require_config 'BR2_PACKAGE_ARDOR_PEDAL=y'
require_config 'BR2_PACKAGE_I2C_TOOLS=y'
require_config 'BR2_PACKAGE_ARDOR_MANAGERD=y'
require_config 'BR2_PACKAGE_OPENSSH=y'
require_config 'BR2_PACKAGE_CA_CERTIFICATES=y'
require_config 'BR2_ROOTFS_DEVICE_CREATION_DYNAMIC_EUDEV=y'
require_config '# BR2_TARGET_GENERIC_REMOUNT_ROOTFS_RW is not set'
require_config 'BR2_LINUX_KERNEL_CUSTOM_TARBALL_LOCATION="$(call github,raspberrypi,linux,256d6b4bc33527fae9967773b2a0d3b92e1bd000)/linux-256d6b4bc33527fae9967773b2a0d3b92e1bd000.tar.gz"'
require_config 'BR2_ROOTFS_POST_IMAGE_SCRIPT="$(BR2_EXTERNAL_ARDOR_PEDAL_PATH)/board/ardor-pedal/post-image.sh"'

refresh_pruned_kconfig_stamps() {
  for kconfig_stamp in output/build/*/.stamp_dotconfig; do
    [ -f "$kconfig_stamp" ] || continue
    pkg_dir=$(dirname -- "$kconfig_stamp")
    [ -f "$pkg_dir/.stamp_installed" ] || continue
    base_name=$(basename -- "$pkg_dir")
    pruned=0
    case "$base_name" in
      linux-custom)
        [ ! -d "$pkg_dir/drivers" ] && pruned=1
        ;;
      *)
        [ ! -f "$pkg_dir/Makefile" ] && pruned=1
        ;;
    esac
    if [ "$pruned" = "1" ]; then
      for stamp in \
        .stamp_dotconfig \
        .stamp_kconfig_fixup_done \
        .stamp_configured \
        .stamp_built \
        .stamp_staging_installed \
        .stamp_images_installed \
        .stamp_target_installed \
        .stamp_installed; do
        [ -f "$pkg_dir/$stamp" ] && touch "$pkg_dir/$stamp"
      done
    fi
  done
}

if [ "$base_only" = "1" ] && [ -f /buildroot/.ardor-toolchain-kconfig.sha256 ]; then
  sha256sum -c /buildroot/.ardor-toolchain-kconfig.sha256 >/dev/null ||
    die "non-kernel kconfig fragments changed since toolchain image was built; rebuild the Buildroot toolchain image"
  refresh_pruned_kconfig_stamps
fi

if [ "$base_only" != "toolchain" ]; then
  # Buildroot stamps its patch step. Invalidate the cached kernel tree when
  # the Ardor kernel patches or configuration fragment change.
  kernel_dir=output/build/linux-custom
  kernel_inputs=$(sha256sum "$external"/board/ardor-pedal/patches/linux/*.patch \
    "$external/configs/linux-ardor.fragment")
  kernel_stamp="$kernel_dir/.ardor-kernel-inputs"
  if [ ! -f "$kernel_stamp" ] || [ "$(cat "$kernel_stamp")" != "$kernel_inputs" ]; then
    make linux-dirclean BR2_EXTERNAL="$external"
    make linux-patch BR2_EXTERNAL="$external"
    printf '%s\n' "$kernel_inputs" > "$kernel_stamp"
  fi
fi

if [ "$base_only" != "0" ]; then
  if [ "$base_only" = "toolchain" ]; then
    # Build the cross-toolchain, Go, and all non-Linux base packages so that
    # changing linux-ardor.fragment only rebuilds the Linux kernel.
    base_targets=$(
      make -s --no-print-directory show-build-order BR2_EXTERNAL="$external" \
        | tr ' ' '\n' \
        | awk '/^[a-zA-Z0-9._+-]+$/ && $0 != "linux" && $0 != "ardor-pedal" && $0 != "ardor-managerd" && $0 !~ /^rootfs-/ && $0 != "target-finalize"'
    )
    printf '%s\n' "$base_targets" | grep -qx 'host-go' ||
      die "show-build-order did not include host-go"
    # shellcheck disable=SC2086
    set -- $base_targets
  else
    base_targets=$(
      make -s --no-print-directory show-build-order BR2_EXTERNAL="$external" \
        | tr ' ' '\n' \
        | awk '/^[a-zA-Z0-9._+-]+$/ && $0 != "ardor-pedal" && $0 != "ardor-managerd" && $0 !~ /^rootfs-/ && $0 != "target-finalize"'
    )
    printf '%s\n' "$base_targets" | grep -qx 'linux' ||
      die "show-build-order did not include linux"
    printf '%s\n' "$base_targets" | grep -qx 'host-go' ||
      die "show-build-order did not include host-go"
    # shellcheck disable=SC2086
    set -- $base_targets
  fi

  make -j"$ARDOR_BUILD_JOBS" BR2_EXTERNAL="$external" "$@"

  require_executable output/host/bin/aarch64-buildroot-linux-gnu-gcc
  require_executable output/host/bin/go

  # Prune intermediate package build trees while retaining Buildroot stamps,
  # file lists, package .config files (e.g. busybox), kconfig host tools, and
  # the minimal Linux source files required by target-finalize and post-image.sh.
  for pkg_dir in output/build/*; do
    [ -d "$pkg_dir" ] || continue
    base_name=$(basename -- "$pkg_dir")
    case "$base_name" in
      buildroot-config)
        ;;
      linux-custom)
        for drop in \
          Documentation block certs crypto drivers fs io_uring ipc kernel lib mm \
          net rust samples security sound tools usr virt init \
          MAINTAINERS LICENSES CREDITS \
          vmlinux vmlinux.unstripped vmlinux.o vmlinux.a vmlinux.symvers \
          System.map Module.symvers \
          modules.order modules.builtin modules.builtin.modinfo; do
          rm -rf "$pkg_dir/$drop"
        done
        find "$pkg_dir" -maxdepth 1 \
          \( -name '*.o' -o -name '*.a' -o -name '*.ko' -o -name '.*.cmd' \) \
          -delete
        if [ -d "$pkg_dir/arch" ]; then
          find "$pkg_dir/arch" -mindepth 1 -maxdepth 1 \
            ! -name 'arm' \
            ! -name 'arm64' \
            -exec rm -rf {} +
          for arch_dir in "$pkg_dir/arch/arm" "$pkg_dir/arch/arm64"; do
            [ -d "$arch_dir" ] || continue
            find "$arch_dir" -mindepth 1 -maxdepth 1 \
              ! -name 'boot' \
              ! -name 'include' \
              ! -name 'Makefile' \
              ! -name 'Kconfig*' \
              -exec rm -rf {} +
            if [ -d "$arch_dir/boot" ]; then
              find "$arch_dir/boot" -mindepth 1 -maxdepth 1 \
                ! -name 'dts' \
                ! -name 'Makefile' \
                -exec rm -rf {} +
            fi
          done
        fi
        ;;
      *)
        find "$pkg_dir" -mindepth 1 -maxdepth 1 \
          ! -name '.stamp_*' \
          ! -name '.files-list*' \
          ! -name '.config' \
          -exec rm -rf {} +
        ;;
    esac
  done

  if [ "$base_only" = "toolchain" ]; then
    [ ! -d output/build/linux-custom ] ||
      die "toolchain image unexpectedly built the Linux kernel"
    sha256sum \
      "$external/configs/busybox-ntpd.fragment" \
      > /buildroot/.ardor-toolchain-kconfig.sha256
    exit 0
  fi

  require_file output/images/Image
  require_file output/images/bcm2711-rpi-4-b.dtb
  kernel_release=$(
    make -C output/build/linux-custom ARCH=arm64 --no-print-directory -s kernelrelease
  )
  [ -n "$kernel_release" ] ||
    die "pruned linux-custom cannot resolve kernelrelease"
  [ -d "output/target/lib/modules/$kernel_release" ] ||
    die "missing target modules directory for $kernel_release"
  for ov in vc4-kms-v3d vc4-kms-v3d-pi4 rpi-codeczero vc4-kms-dsi-ili9881-5inch; do
    require_file "output/build/linux-custom/arch/arm/boot/dts/overlays/${ov}-overlay.dts"
  done
  sha256sum \
    "$external/configs/busybox-ntpd.fragment" \
    "$external/configs/linux-ardor.fragment" \
    > /buildroot/.ardor-base-kconfig.sha256
  exit 0
fi

export ARDOR_FETCHCONTENT_BASE_DIR="${ARDOR_FETCHCONTENT_BASE_DIR:-/buildroot/.cache/fetchcontent}"
mkdir -p "$ARDOR_FETCHCONTENT_BASE_DIR"
# Preserve downloaded *-src checkouts across ardor-pedal-dirclean, but clear
# generated *-build / *-subbuild directories so CMake always reconfigures
# cleanly against the current source tree and toolchain.
find "$ARDOR_FETCHCONTENT_BASE_DIR" -mindepth 1 -maxdepth 1 \
  \( -name '*-build' -o -name '*-subbuild' \) \
  -exec rm -rf {} +

# When a cached *-src checkout already matches the exact commit SHA pinned in
# CMakeLists.txt, pass FETCHCONTENT_SOURCE_DIR_* so CMake skips re-cloning.
extract_fetchcontent_tag() {
  dep_name=$1
  awk -v dep="$dep_name" '
    $0 ~ "^[[:space:]]*" dep "[[:space:]]*$" { in_dep = 1; next }
    in_dep && /^[[:space:]]*GIT_TAG[[:space:]]+/ { print $2; exit }
    in_dep && /\)/ { in_dep = 0 }
  ' /ardor/CMakeLists.txt
}

reuse_or_clear_fetchcontent() {
  dep_name=$1
  dir_prefix=$2
  env_var=$3
  required_subpath=${4:-}
  src_dir="$ARDOR_FETCHCONTENT_BASE_DIR/${dir_prefix}-src"
  expected_tag=$(extract_fetchcontent_tag "$dep_name")
  if [ -n "$expected_tag" ] && [ -d "$src_dir/.git" ]; then
    actual_head=$(git -C "$src_dir" rev-parse HEAD 2>/dev/null || true)
    subpath_ok=1
    if [ -n "$required_subpath" ] && [ ! -e "$src_dir/$required_subpath" ]; then
      subpath_ok=0
    fi
    if [ "$actual_head" = "$expected_tag" ] && [ "$subpath_ok" = "1" ]; then
      eval "export $env_var=\"\$src_dir\""
      return 0
    fi
  fi
  rm -rf "$src_dir"
}

reuse_or_clear_fetchcontent miniaudio miniaudio ARDOR_FETCHCONTENT_SOURCE_DIR_MINIAUDIO miniaudio.h
reuse_or_clear_fetchcontent NeuralAmpModelerCore neuralampmodelercore ARDOR_FETCHCONTENT_SOURCE_DIR_NEURALAMPMODELERCORE Dependencies/eigen/Eigen
reuse_or_clear_fetchcontent lvgl lvgl ARDOR_FETCHCONTENT_SOURCE_DIR_LVGL lvgl.h

if command -v ccache >/dev/null 2>&1; then
  export ARDOR_USE_CCACHE=1
  export CCACHE_DIR="${ARDOR_CCACHE_DIR:-/buildroot/.cache/ccache}"
  export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-500M}"
  export CCACHE_COMPILERCHECK=content
  export CCACHE_BASEDIR=/buildroot/output/build/ardor-pedal-1.0
  export CCACHE_NOHASHDIR=1
  export CCACHE_SLOPPINESS=time_macros
  mkdir -p "$CCACHE_DIR"
fi

# Prebuilt base images prune intermediate source trees for kconfig packages
# (busybox, linux). Fresh Git checkouts give mounted config fragments newer
# mtimes than the frozen .stamp_dotconfig files, which would make Buildroot
# attempt merge_config / make oldconfig inside pruned directories.
if [ -f /buildroot/.ardor-base-kconfig.sha256 ]; then
  sha256sum -c /buildroot/.ardor-base-kconfig.sha256 >/dev/null ||
    die "kconfig fragments changed since base image was built; rebuild the Buildroot base image"
fi
refresh_pruned_kconfig_stamps

make ardor-managerd-dirclean BR2_EXTERNAL="$external"
make ardor-pedal-dirclean BR2_EXTERNAL="$external"
make -j"$ARDOR_BUILD_JOBS" BR2_EXTERNAL="$external"

if [ "${ARDOR_USE_CCACHE:-0}" = "1" ]; then
  ccache -s || true
fi

require_executable output/target/usr/bin/ardor-pedal
require_executable output/target/usr/sbin/i2ctransfer
require_executable output/target/usr/bin/ardor-managerd
require_executable output/target/usr/bin/ardor-updater
require_executable output/target/etc/init.d/S97ardor-update-recovery
require_executable output/target/etc/init.d/S98ardor-managerd
require_executable output/target/etc/init.d/S99ardor-pedal
require_file output/target/etc/ardor-managerd.env
require_file output/target/etc/ardor-release.json
require_file output/images/Image
require_file output/images/bcm2711-rpi-4-b.dtb
for overlay in ardor-tac5212 rpi-codeczero; do
  require_file "output/target/usr/share/ardor-pedal/overlays/$overlay.dtbo"
  require_file "output/images/boot-staging/overlays/$overlay.dtbo"
done
find output/target/lib/modules -name 'snd-soc-tac5212.ko*' -print -quit | grep -q . ||
  die "TAC5212 module is missing from the target filesystem"
require_file output/images/boot.vfat
require_file output/images/rootfs.ext4
require_file output/images/data.ext4
require_file output/images/sdcard.img

file output/target/usr/bin/ardor-pedal | grep -q 'ELF 64-bit.*ARM aarch64' ||
  die "ardor-pedal is not an AArch64 ELF executable"
file output/target/usr/bin/ardor-managerd | grep -q 'ELF 64-bit.*ARM aarch64' ||
  die "ardor-managerd is not an AArch64 ELF executable"
file output/target/usr/bin/ardor-updater | grep -q 'ELF 64-bit.*ARM aarch64' ||
  die "ardor-updater is not an AArch64 ELF executable"

if [ -n "${ARDOR_STAGING_PAYLOAD_DIR:-}" ]; then
  rm -rf "$ARDOR_STAGING_PAYLOAD_DIR"
  mkdir -p "$ARDOR_STAGING_PAYLOAD_DIR"
  cp output/target/usr/bin/ardor-pedal "$ARDOR_STAGING_PAYLOAD_DIR/ardor-pedal"
  cp output/target/usr/bin/ardor-managerd "$ARDOR_STAGING_PAYLOAD_DIR/ardor-managerd"
  cp output/target/usr/bin/ardor-updater "$ARDOR_STAGING_PAYLOAD_DIR/ardor-updater"
  chown -R "$ARDOR_HOST_UID:$ARDOR_HOST_GID" "$ARDOR_STAGING_PAYLOAD_DIR" 2>/dev/null || true
fi

cp output/images/sdcard.img "$ARDOR_STAGING_IMAGE"
chown "$ARDOR_HOST_UID:$ARDOR_HOST_GID" "$ARDOR_STAGING_IMAGE" 2>/dev/null || true
sha256sum "$ARDOR_STAGING_IMAGE"
