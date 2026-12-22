#!/bin/sh
# Checks that the stop of the manager waits for the end of the old process. The
# start does nothing while that process runs, so the pedal would have no manager.
set -eu

SCRIPT_PATH="${1:-buildroot/external/package/ardor-managerd/S98ardor-managerd}"
tmp=$(mktemp -d)
manager=
trap '[ -z "$manager" ] || kill -9 "$manager" 2>/dev/null || :; rm -rf "$tmp"' EXIT

fail() { echo "FAIL: $1" >&2; exit 1; }

sed "s|^PID=.*|PID=$tmp/pid|" "$SCRIPT_PATH" > "$tmp/service"
grep -q "^PID=$tmp/pid$" "$tmp/service" || fail "the script has no PID line"

mkdir "$tmp/bin"
cat > "$tmp/bin/start-stop-daemon" <<'STUB'
#!/bin/sh
# Only "-K -p <file>" is necessary for this test.
kill "$(cat "$3")" 2>/dev/null
STUB
chmod +x "$tmp/bin/start-stop-daemon"

# The manager is not a child of this shell, so it leaves no zombie process.
cat > "$tmp/manager" <<'MANAGER'
trap 'sleep 1; exit 0' TERM
while :; do sleep 0.05; done
MANAGER
(sh "$tmp/manager" & echo $! > "$tmp/pid")
manager=$(cat "$tmp/pid")
sleep 0.3

PATH="$tmp/bin:$PATH" sh "$tmp/service" stop >/dev/null || fail "the stop reported an error"
if kill -0 "$manager" 2>/dev/null; then fail "the stop returned before the manager ended"; fi
[ ! -e "$tmp/pid" ] || fail "the stop kept the old PID file"

# A stop with no manager is not an error.
PATH="$tmp/bin:$PATH" sh "$tmp/service" stop >/dev/null 2>&1 || fail "a second stop reported an error"
echo "managerd stop checks passed"
