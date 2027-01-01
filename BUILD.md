# Building the Ardor Pedal Image

This produces a bootable SD-card image for a Raspberry Pi 4B with the Raspberry
Pi Touch Display 2 over DSI. The image is built inside Docker; macOS and Linux
hosts need Docker only.

The build pins Buildroot 2025.02.15 and preserves the Raspberry Pi Linux 6.18,
firmware, display, touch, Codec Zero, and data-partition stack that is already
validated on the pedal.

## What Gets Built

`sdcard.img` is a full disk image with three partitions:

| Partition | FS | Contents |
|---|---|---|
| `p1` boot | FAT32 | firmware blobs, kernel `Image`, DTB, overlays, `config.txt` |
| `p2` root | ext4 (ro) | Buildroot rootfs, `ardor-pedal`, `ardor-managerd` |
| `p3` data | ext4 (rw) | presets, NAM models, IRs at `/opt/ardor-pedal` |

The key Buildroot files are under `buildroot/external/`:

- `configs/ardor-pedal.fragment`: Ardor-specific settings and intentional
  overrides of the upstream Raspberry Pi 4 base configuration.
- `configs/raspberrypi4_ardor_pedal_defconfig`: normalized generated defconfig.
- `board/ardor-pedal/setup-defconfig.sh`: regenerates or checks the defconfig.
- `board/ardor-pedal/post-image.sh`: assembles verified boot, root, data, and SD
  images.
- `package/ardor-pedal/`: realtime pedal app package and init script.
- `package/ardor-managerd/`: Go REST daemon package and init script.

## Prerequisites

- Docker Desktop on macOS, or Docker Engine on Linux.
- An SD card and Pi 4 for device validation.
- `jq` for the Mac-side REST checks below.

Build settings are defined once in `buildroot/buildroot-version.env`:

```text
Buildroot release: 2025.02.15
Buildroot volume:  buildroot_2025_02_15
Container image:   ubuntu:24.04
Output image:      ./sdcard.img
Target:            AArch64 Raspberry Pi 4
```

The default Buildroot volume is separate from earlier 2024.02 or amd64 volumes.
Do not delete those earlier volumes until the LTS image has passed hardware
validation and a rollback image has been preserved.

## Build

From the repository root, run:

```sh
./scripts/build-image.sh
```

The script:

1. Checks that the selected Docker image matches Docker's native host
   architecture. Apple Silicon builds therefore run in an arm64 container;
   x86_64 hosts use amd64.
2. Downloads and SHA-256 verifies the exact Buildroot archive into an empty,
   versioned Docker volume.
3. Checks that the normalized Ardor defconfig matches Buildroot's 2025.02.15
   Raspberry Pi 4 base plus `ardor-pedal.fragment`.
4. Verifies that toolchain headers come from the pinned Linux 6.18 source
   (declared as Buildroot's `6.12 or later` compatibility floor), the AArch64
   target selection, host-Go support, and both Ardor packages before compiling.
5. Cleans both local packages so Buildroot re-syncs the current repository.
6. Verifies both AArch64 executables, init scripts, environment files, boot
   files, filesystems, and `sdcard.img`.
7. Publishes `sdcard.img` atomically and prints its SHA-256.

Useful overrides:

```sh
ARDOR_BUILD_JOBS=8 ./scripts/build-image.sh
ARDOR_OUTPUT_IMAGE=artifacts/ardor-pedal.img ./scripts/build-image.sh
ARDOR_BUILDROOT_VOLUME=buildroot_2025_02_15_test ./scripts/build-image.sh
ARDOR_DOCKER_IMAGE=ubuntu:24.04 ./scripts/build-image.sh
```

`ARDOR_BUILDROOT_DL_DIR` may point at a persistent host directory for downloaded
Buildroot sources. `ARDOR_FETCHCONTENT_DIR`, `ARDOR_RUST_CACHE_DIR`, and
`ARDOR_CCACHE_DIR` optionally mount host-side caches for `ardor-pedal`'s CMake
FetchContent checkouts, Rust NAM artifacts, and C/C++ compiler objects. Setting
`ARDOR_BUILDROOT_VOLUME=none` runs directly against `/buildroot` inside a
pre-built base container image (created by `scripts/build-buildroot-base.sh`).

The first build downloads and compiles the toolchain and kernel. Later builds
reuse the versioned volume (or pre-built base image) and rebuild only the two
Ardor packages (`pedal-poc`, `ardor-splash`, `ardor-managerd`, and
`ardor-updater`) from the current working tree.

### Defconfig Maintenance

The generated defconfig must never be edited by hand. Regenerate it from an
exact Buildroot 2025.02.15 checkout:

```sh
cd /path/to/buildroot-2025.02.15
/absolute/path/to/Ardor/buildroot/external/board/ardor-pedal/setup-defconfig.sh \
  --write /absolute/path/to/Ardor/buildroot/external
```

The complete image build runs the corresponding `--check` mode and fails if the
checked-in defconfig is stale.

### Inspect Or Reset The Build Cache

```sh
. buildroot/buildroot-version.env
docker volume inspect "$BUILDROOT_DOCKER_VOLUME"
docker volume rm "$BUILDROOT_DOCKER_VOLUME"
```

Removing this volume discards the incremental cache. Do not remove it while a
release candidate is being compared with a prior image. A non-empty volume from
another Buildroot release is rejected rather than modified in place.

## Releases

Releases are started manually with `.github/workflows/release.yml`. Merge the
PRs you want into `main`, then open **Actions → Build and release → Run workflow**,
select **main**, and click **Run workflow** once for the whole batch. The manual
trigger becomes available after this workflow is merged into the default branch.
You can also start it from the CLI:

```sh
gh workflow run release.yml --ref main
```

PRs and pushes to `main` still run normal CI; they do not start a release. The
release workflow only accepts `main` and builds the commit selected when the run
is requested. Later merges are left for the next release. Each manual run builds
the full release, even if the latest commit only changes documentation.

The workflow derives its numeric `v0.1.<build>` tag from the run creation time
and publishes the Raspberry Pi image, signed OTA bundle, and Windows and Linux
CLAP packages after their required checks pass. Releases run one at a time. To retry the same version and commit,
use **Re-run failed jobs**. Starting a new release run allocates a new version.
If a build fails before publication, the draft stays hidden from stable updates.

Publishing dispatches the **macOS release packages** workflow at the release tag.
It builds and validates both Apple Silicon CLAP packages, then adds them and their
checksums to that release. A queued Mac build can continue while another release
starts. If the Mac workflow fails, use **Re-run failed jobs** on its own run. If
the dispatch fails, retry the dispatch job or run the workflow with the published
tag in place of the example below:

```sh
gh workflow run release-macos.yml --ref v0.1.123
```

The Buildroot base system (cross-toolchain, Linux 6.18 kernel, and base rootfs
packages) is published to GHCR (`ghcr.io/<owner>/ardor-buildroot-base`) keyed by
a content hash of the Buildroot version, defconfig/kernel fragments, patches,
package dependencies, and container scripts. **Warm Buildroot base image** runs
after relevant pushes to `main` and can also be started manually on `main`.
Stable and beta releases pull the prepared base and rebuild `ardor-pedal`,
`ardor-managerd`, and the final SD-card image. Releases build the base themselves
if it is missing. A separate pre-kernel GHCR layer supplies the C/C++, Go, and
Rust toolchains plus all non-Linux base packages, so changing only
`linux-ardor.fragment` rebuilds only the trimmed Linux kernel.

The compressed Raspberry Pi image is cached by a content hash of its Buildroot
configuration, build scripts, pedal sources, third-party headers, embedded app
sources, and manager-daemon sources. Within a release run, the cache can reuse a
completed build when rerun. Each image contains its release version and commit,
so images are not reused across releases.

Each release also contains a signed `ardor-device-<version>-linux-aarch64`
application bundle for OTA-capable images. The bundle replaces `ardor-pedal` and
`ardor-managerd` on the writable data partition; it never writes the boot, root,
or user-data partitions. Existing devices must first flash an OTA-capable
bootstrap image containing the immutable updater and recovery-aware init scripts.

Release signing requires the protected `ARDOR_OTA_PRIVATE_KEY_BASE64` Actions
secret and matching `ARDOR_OTA_PUBLIC_KEY_BASE64` repository variable. Both are
raw Ed25519 keys encoded with standard base64; only the public key is embedded in
the firmware image. The release workflow fails closed when either is missing or
the keys do not match.

### Device betas

Once the workflow is on the default branch, open
**Actions → Build and release device beta**, select the branch containing the
changes you want to test, and run it. It publishes the Raspberry Pi
image and signed OTA bundle as a GitHub prerelease after artifact verification.
Use the same signing configuration as the stable workflow.

Install a stable release that includes **Setup → Advanced**, then enable
**Beta builds** there. In **Updates**, choose **Check for updates** and install the
offered build. With beta builds enabled, the device considers both channels and
offers the newer version. Disabling beta builds makes future checks stable-only.
The installed build stays active until a newer stable release is installed.

**Setup → Advanced → Reboot pedal** restarts the entire device after confirmation.

Write commit subjects using the Conventional Commits format, for example:

```text
feat(manager): add preset import
fix(firmware): restore codec initialization
docs: document first boot
```

The release workflow regenerates `CHANGELOG.md` from those messages and commits
the result back to `main` with a CI-skipping release commit. Repository settings
must allow GitHub Actions read/write access to contents; protected-branch rules
must also allow the Actions bot to update `CHANGELOG.md`. If that push fails
(for example, because `main` advances during generation), the workflow warns and
the generated changelog remains attached to the release.

## Preserve A Rollback Image

Before the first LTS build overwrites `sdcard.img`, preserve the current known
good image:

```sh
cp -n sdcard.img sdcard.pre-buildroot-2025.02.15.img
shasum -a 256 sdcard.pre-buildroot-2025.02.15.img \
  > sdcard.pre-buildroot-2025.02.15.img.sha256
shasum -a 256 -c sdcard.pre-buildroot-2025.02.15.img.sha256
```

Keep the image and checksum outside Git. If the new image fails any boot,
display, touch, controls, audio, filesystem, or API check, reflash this image
before investigating further.

## Flash On macOS

First identify and inspect the removable SD card:

```sh
diskutil list
diskutil info /dev/disk4
```

Only continue after `diskutil info` identifies the intended removable SD card.
The disk number is an example; selecting an internal disk is destructive.

```sh
diskutil unmountDisk /dev/disk4
sudo dd if=sdcard.img of=/dev/rdisk4 bs=4m status=progress
sync
diskutil eject /dev/disk4
```

## First Boot And Device Checks

The pedal uses DHCP and SSH is enabled. The development image uses root password
`ardor`. The root filesystem is read-only; presets and uploaded assets are stored
on the writable `/opt/ardor-pedal` data partition.

Connect to the known development device:

```sh
ssh root@192.168.88.12
```

On the Pi, verify services, storage, and audio devices:

```sh
ls -l /usr/bin/ardor-pedal /usr/bin/ardor-managerd
ls -l /etc/init.d/S99ardor-pedal /etc/init.d/S98ardor-managerd
cat /etc/ardor-managerd.env
ps | grep -E 'ardor-pedal|ardor-managerd'
netstat -lnt | grep ':8080'
mount | grep -E ' on / |/opt/ardor-pedal'
ls -l /opt/ardor-pedal/presets/bank-000/
aplay -l
arecord -l
```

Expected development defaults:

- `S99ardor-pedal` and `S98ardor-managerd` are executable and both processes
  are running.
- Port 8080 is listening.
- `/` is mounted read-only and `/opt/ardor-pedal` is mounted read-write.
- Four seeded presets, `preset-0.json` through `preset-3.json`, exist.
- `ARDOR_API_AUTH=on` and `ARDOR_MDNS=on` appear in
  `/etc/ardor-managerd.env`. The pedal displays a first-time local setup code.
- Codec Zero capture and playback devices appear in `arecord -l` and `aplay -l`.

### Wi-Fi Provisioning

The image includes the Raspberry Pi 4 Wi-Fi firmware and `wpa_supplicant`, but
does not contain a network name or password. This keeps credentials out of the
image and allows them to be changed without reflashing. On the pedal's preset
screen, tap the gear between **Bank+** and **Edit**, choose **Wi-Fi**, and enter
the network name, password, and two-letter country code. The same menu is
available in Ardor Manager after connecting over Ethernet. Saving writes the
credentials to the writable data partition and restarts Wi-Fi after returning
the response, so the current connection may briefly drop.

For headless recovery, connect by Ethernet or serial console, then create the
same configuration manually:

```sh
mkdir -p /opt/ardor-pedal/wifi
cat > /opt/ardor-pedal/wifi/wpa_supplicant.conf <<'EOF'
ctrl_interface=/run/wpa_supplicant
update_config=0
country=HU

network={
    ssid="your-network-name"
    psk="your-network-password"
}
EOF
chmod 600 /opt/ardor-pedal/wifi/wpa_supplicant.conf
/etc/init.d/S42wifi start
```

Replace `HU` with the device's operating country. The service uses `wlan0` and
obtains its address via DHCP. Confirm the connection with
`wpa_cli -i wlan0 status` and `ip addr show wlan0`.

For a trusted development image, the same configuration can be embedded during
the build. Store it outside Git (for example, in
`.secrets/wpa_supplicant.conf`), then run:

```sh
ARDOR_WIFI_CONFIG=.secrets/wpa_supplicant.conf ./scripts/build-image.sh
```

The configuration is mounted read-only into the build container and copied with
mode `0600` to the image's writable data partition. Anyone with physical access
to the SD card can recover this credential.

### REST API Smoke Checks

Run these from the Mac. They do not modify assets or presets:

```sh
curl -fsS http://192.168.88.12:8080/api/device | jq .
curl -fsS http://192.168.88.12:8080/api/auth/status | jq .
curl -sS -o /tmp/ardor-protected.json -w '%{http_code}\n' \
  http://192.168.88.12:8080/api/presets
jq -e '.error == "unauthorized"' /tmp/ardor-protected.json
```

Before setup, `/api/device` remains readable and reports
`localAuthState: "setup_required"`; protected asset and preset requests return
HTTP 401. Complete setup through the device-hosted manager, then verify preset
and asset operations from its authenticated browser session.

## Fast Application Iteration

The LAN script leaves `/usr/bin/ardor-updater` unchanged. Flash a new image
to test updater changes. The audio health check requires at least 80% of the
nominal callback rate over ten seconds, using the reported block duration.

Rebuild and deploy both `/usr/bin/ardor-pedal` and
`/usr/bin/ardor-managerd`, including the embedded browser manager:

```sh
./scripts/deploy-lan.sh 192.168.88.12
```

This command requires a Buildroot volume initialized by `scripts/build-image.sh`,
the manager's Node dependencies, and Go 1.22 or newer. It uses the repository
Node version to rebuild the embedded UI, cross-compiles the pure-Go manager
daemon for Linux ARM64, runs `ardor-pedal-dirclean`, uploads both rebuilt
binaries over legacy SCP, temporarily remounts root read-write, enables local
authentication, and restarts `S98ardor-managerd` followed by
`S99ardor-pedal`.

When SSH keys are not configured, the deploy script opens one short-lived SSH
control connection and reuses it for every upload and the remote install. Enter
the development device password once at its prompt; the script never stores the
password.

The Docker build path persists its APT package and index caches in two Docker
volumes named from the Buildroot volume by default. It also shows APT output and
uses a 60-second per-connection timeout with retries, so a mirror problem is
visible rather than appearing as a silent Docker hang. Override the cache
volumes with `ARDOR_APT_CACHE_VOLUME` and `ARDOR_APT_LISTS_VOLUME`, or adjust
the timeout with `ARDOR_APT_TIMEOUT`. If the default Ubuntu archive is slow on
your network, select another mirror for the deployment, for example:

```sh
ARDOR_APT_MIRROR=http://hu.archive.ubuntu.com/ubuntu \
  ./scripts/deploy-lan.sh 192.168.88.12
```

Use `ARDOR_SKIP_BUILD=1` only when both repository-root binaries already exist.
Use `ARDOR_SKIP_WEB_BUILD=1` to reuse the currently embedded UI, or
`ARDOR_LOCAL_AUTH=preserve` when the remote image's existing authentication
setting must not be changed.

Changes to Buildroot packages, init scripts, rootfs overlay, kernel, firmware,
overlays, or partitions still require a complete image build and flash.

## Troubleshooting

| Failure | Meaning | Action |
|---|---|---|
| Docker image architecture mismatch | A stale image tag points at an emulated architecture | Run `docker pull ubuntu:24.04`, then rerun the build |
| Volume marker mismatch | The named volume belongs to another Buildroot release | Use the default versioned volume or a new empty override volume |
| Defconfig is stale | Fragment/base and generated defconfig differ | Run the generator with `--write` in the exact LTS checkout and commit the result |
| Host-Go support missing | The selected host/config cannot build Go target packages | Confirm a native arm64 or amd64 image and Buildroot 2025.02.15 |
| Overlay source missing | Linux build state does not match the pinned source | Run `make linux-dirclean` in the versioned volume and rebuild |
| Ardor source edit absent | A local package retained stale synced sources | Use the complete builder or LAN deploy script; both run package `dirclean` |

### Read The Event Logs

The pedal and the manager keep their messages after a crash or a power cycle:

```sh
ls /opt/ardor-pedal/system/logs
tail -n 100 /opt/ardor-pedal/system/logs/pedal.log
tail -n 100 /opt/ardor-pedal/system/logs/managerd.log
```

Rotation keeps the newest 512 KiB in one archive per log (`*.log.1`).
Active logs can exceed that threshold between checks. The pedal checks every
second during operation and the manager checks every minute. The pedal has no
clock with a battery, so the time can be wrong. The run time after the `+` is
always correct.

## Hardware Notes

- The panel is native 720x1280 portrait; the UI runs rotated 270 degrees as
  1280x720 landscape because the installed panel is upside down.
- LVGL fbdev uses full render mode and double buffering so the entire frame is
  rotated together.
- Touch reports native portrait coordinates; LVGL applies the selected display
  rotation to align touch with the landscape UI.
- A release candidate is not accepted until display, touch, hardware controls,
  Codec Zero audio, preset switching, networking, SSH, manager daemon, and REST
  checks all pass on the Pi.

## Deferred Work

- Evaluate a newer Raspberry Pi kernel and matching firmware as a separate
  hardware-compatibility project covering display timing, touch, controls,
  Codec Zero, realtime audio, and rollback.
- Evaluate Buildroot 2026.05 only after the 2025.02 LTS image is stable.
- Add CI checks for defconfig drift, shell syntax, package metadata, and
  eventually complete image builds.
- Replace per-run Ubuntu dependency installation with a pinned build container
  when build frequency justifies maintaining one.
- Remove compatibility overrides only after upstream defaults pass the full
  hardware validation matrix.
