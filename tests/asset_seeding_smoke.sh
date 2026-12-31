#!/bin/sh
set -eu

SCRIPT_PATH="${1:-buildroot/external/package/ardor-pedal/S99ardor-pedal}"

sh -n "$SCRIPT_PATH"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/src/assets/sub" "$tmp/src/models" "$tmp/data" "$tmp/etc"
printf 'release-1\n' > "$tmp/etc/ardor-release.json"
printf 'nested\n' > "$tmp/src/assets/sub/a.bin"
printf 'sibling\n' > "$tmp/src/assets/z.bin"
printf 'model1\n' > "$tmp/src/models/m.nam"

awk '/^seed_missing_tree\(\)/,/^touchscreen_ready\(\)/' "$SCRIPT_PATH" \
  | sed '/^touchscreen_ready/d' \
  | sed "s|/etc/ardor-release.json|$tmp/etc/ardor-release.json|g" \
  | sed "s|/usr/share/ardor-pedal|$tmp/src|g" > "$tmp/funcs.sh"

DATA_ROOT="$tmp/data"
. "$tmp/funcs.sh"

# 1) Simulate a failed copy of a nested asset: seeding must fail, skip writing
#    the release stamp, leave no partial target behind, and still place sibling
#    assets in the right parent directory.
cp() {
  case "$1" in
    */a.bin) return 1 ;;
    *) command cp "$@" ;;
  esac
}
if seed_missing_assets; then
  echo "FAIL: seed_missing_assets succeeded despite failed copy" >&2
  exit 1
fi
[ ! -e "$DATA_ROOT/.assets-seeded-release" ] || { echo "FAIL: stamp written on failed copy" >&2; exit 1; }
[ ! -e "$DATA_ROOT/assets/sub/a.bin" ] || { echo "FAIL: failed asset should not exist" >&2; exit 1; }
[ -f "$DATA_ROOT/assets/z.bin" ] || { echo "FAIL: sibling asset z.bin missing after subdirectory recursion" >&2; exit 1; }
[ -f "$DATA_ROOT/models/m.nam" ] || { echo "FAIL: healthy model m.nam should have been copied" >&2; exit 1; }

# 2) Second invocation with cp restored must recover the missing asset and write the stamp.
unset -f cp
seed_missing_assets
[ -f "$DATA_ROOT/assets/sub/a.bin" ] || { echo "FAIL: second invocation did not recover a.bin" >&2; exit 1; }
[ -f "$DATA_ROOT/.assets-seeded-release" ] || { echo "FAIL: stamp not written after full success" >&2; exit 1; }
cmp -s "$tmp/etc/ardor-release.json" "$DATA_ROOT/.assets-seeded-release" || { echo "FAIL: stamp mismatch" >&2; exit 1; }

# 3) Third invocation with matching release stamp must fast-path without copying.
cp() { echo "FAIL: cp invoked despite valid release stamp" >&2; return 1; }
seed_missing_assets

# 4) Audio CPU affinity must still be configured when PARALLEL_RIGS=0 so audio
#    stays on isolated cores even without parallel rig workers.
awk '/^: "\$\{DATA_ROOT:/,/^# The data partition/' "$SCRIPT_PATH" \
  | sed '/^# The data partition/d' > "$tmp/args.sh"
check_args() {
  out=$(sh -c "
    PARALLEL_RIGS=$1
    AUDIO_CPU=$2
    . \"$tmp/args.sh\"
    printf '%s|%s\n' \"\$audio_cpu_args\" \"\$parallel_rig_args\"
  ")
  [ "$out" = "$3" ] || { echo "FAIL: unexpected args for PARALLEL_RIGS=$1 AUDIO_CPU=$2: got [$out], want [$3]" >&2; exit 1; }
}
check_args 0 2 "--audio-cpu 2|"
check_args 1 2 "--audio-cpu 2|--parallel-rigs --rig-worker-cpu 3 --wdw-dry-worker-cpu 0 --wdw-wet-worker-cpu 1"
check_args 0 -1 "|"
