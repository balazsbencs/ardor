#!/bin/sh
set -eu

die() {
  echo "build-buildroot-base: $*" >&2
  exit 1
}

normalize_arch() {
  case "$1" in
    arm64|aarch64) echo arm64 ;;
    amd64|x86_64) echo amd64 ;;
    *) echo "$1" ;;
  esac
}

build_mode=1
if [ "${1:-}" = "--toolchain-only" ]; then
  build_mode=toolchain
  shift
fi

[ "$#" -eq 1 ] && [ -n "$1" ] ||
  die "usage: $0 [--toolchain-only] <target-docker-image>"
target_image=$1

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
repo_dir=$(CDPATH= cd -- "$script_dir/.." && pwd -P)
version_file="$repo_dir/buildroot/buildroot-version.env"

[ -f "$version_file" ] || die "missing version manifest: $version_file"
# shellcheck disable=SC1090
. "$version_file"
: "${BUILDROOT_VERSION:?BUILDROOT_VERSION is required}"

command -v docker >/dev/null 2>&1 || die "Docker is required"

base_image=${ARDOR_BASE_DOCKER_IMAGE:-ubuntu:24.04}
download_dir=${ARDOR_BUILDROOT_DL_DIR:-}
enable_rust_nam=${ARDOR_ENABLE_RUST_NAM:-ON}

if [ -z "${ARDOR_BUILD_JOBS:-}" ]; then
  if command -v sysctl >/dev/null 2>&1 &&
      jobs=$(sysctl -n hw.ncpu 2>/dev/null); then
    :
  else
    jobs=$(getconf _NPROCESSORS_ONLN)
  fi
else
  jobs=$ARDOR_BUILD_JOBS
fi

case "$jobs" in
  ''|0|*[!0-9]*) die "ARDOR_BUILD_JOBS must be a positive integer" ;;
esac

if [ -n "$download_dir" ]; then
  case "$download_dir" in
    /*) ;;
    *) download_dir="$repo_dir/$download_dir" ;;
  esac
  mkdir -p "$download_dir"
fi

docker_host_raw=$(docker info --format '{{.Architecture}}') ||
  die "Docker daemon is unavailable"
docker_host_arch=$(normalize_arch "$docker_host_raw")

if ! docker image inspect "$base_image" >/dev/null 2>&1; then
  docker pull "$base_image" || die "could not pull base Docker image: $base_image"
fi

image_arch=$(normalize_arch "$(docker image inspect "$base_image" --format '{{.Architecture}}')")
if [ "$image_arch" != "$docker_host_arch" ]; then
  echo "Refreshing $base_image for native $docker_host_arch execution..."
  docker pull "$base_image" || die "could not refresh base Docker image: $base_image"
  image_arch=$(normalize_arch "$(docker image inspect "$base_image" --format '{{.Architecture}}')")
fi

[ "$image_arch" = "$docker_host_arch" ] ||
  die "Docker image architecture $image_arch does not match host $docker_host_arch"

container="ardor-buildroot-base-$$"
cleanup() {
  docker rm -f "$container" >/dev/null 2>&1 || true
}
trap cleanup EXIT HUP INT TERM

set -- docker run \
  --name "$container" \
  -v "$repo_dir:/ardor:ro" \
  -w /buildroot

if [ -n "$download_dir" ]; then
  set -- "$@" -v "$download_dir:/buildroot-dl"
fi

# Pass build-time settings via env(1) instead of `docker run -e` so
# `docker commit` does not bake the build mode or host mount paths
# into the published image's default environment.
"$@" "$base_image" \
  env \
    FORCE_UNSAFE_CONFIGURE=1 \
    ARDOR_BUILD_BASE_ONLY="$build_mode" \
    ARDOR_BUILD_JOBS="$jobs" \
    ARDOR_ENABLE_RUST_NAM="$enable_rust_nam" \
    ARDOR_BUILDROOT_DL_DIR="${download_dir:+/buildroot-dl}" \
    /ardor/scripts/build-image-in-container.sh

docker commit \
  --change 'WORKDIR /buildroot' \
  --change 'CMD ["/bin/bash"]' \
  --message "Buildroot $BUILDROOT_VERSION base image for Ardor ($docker_host_arch)" \
  "$container" "$target_image" >/dev/null

docker image inspect "$target_image" --format 'Built base image {{index .RepoTags 0}} ({{.Architecture}}, {{.Size}} bytes)'
