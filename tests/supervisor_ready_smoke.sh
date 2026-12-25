#!/bin/sh
# Checks how the supervisor waits for the first audio of the pedal.
set -eu

SCRIPT_PATH="${1:-buildroot/external/package/ardor-pedal/S99ardor-pedal}"
tmp=$(mktemp -d)
child=
cleanup() {
  [ -z "$child" ] || kill -9 "$child" 2>/dev/null || :
  rm -rf "$tmp"
}
trap cleanup EXIT

fail() { echo "FAIL: $1" >&2; exit 1; }

awk '/^wait_for_audio\(\)/,/^}/' "$SCRIPT_PATH" > "$tmp/funcs.sh"
[ -s "$tmp/funcs.sh" ] || fail "wait_for_audio is missing"
. "$tmp/funcs.sh"

# The test controls the clock: each call is one second.
seconds=0
uptime_seconds() { seconds=$((seconds + 1)); uptime_now=$seconds; }

AUDIO_READY_FILE="$tmp/ready"
AUDIO_READY_TIMEOUT=5

# 1) A process that never becomes ready is stopped after the timeout.
sleep 60 &
child=$!
if wait_for_audio "$child" 2>/dev/null; then fail "a hung start was reported as ready"; fi
wait "$child" 2>/dev/null || :
kill -0 "$child" 2>/dev/null && fail "the hung process still runs"
[ "$seconds" -le 8 ] || fail "the wait was longer than the timeout"

# 2) A process with the ready file is ready and still runs.
sleep 60 &
child=$!
: > "$AUDIO_READY_FILE"
wait_for_audio "$child" || fail "a ready process was not accepted"
kill -0 "$child" 2>/dev/null || fail "a ready process was stopped"
kill -9 "$child"
wait "$child" 2>/dev/null || :
rm -f "$AUDIO_READY_FILE"

# 3) A process that exits before it is ready ends the wait immediately.
seconds=0
AUDIO_READY_TIMEOUT=1000
sh -c 'exit 3' &
child=$!
wait "$child" 2>/dev/null || :
if wait_for_audio "$child"; then fail "an exited process was reported as ready"; fi
[ "$seconds" -le 3 ] || fail "the wait did not stop after the process exited"

# 4) The timeout 0 disables the limit.
seconds=0
AUDIO_READY_TIMEOUT=0
(sleep 1; : > "$AUDIO_READY_FILE"; exec sleep 60) &
child=$!
wait_for_audio "$child" || fail "the disabled timeout stopped the process"

echo "supervisor ready smoke passed"
