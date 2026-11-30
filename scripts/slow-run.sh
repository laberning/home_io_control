#!/usr/bin/env bash
# Run a command under the machine-wide lock for slow runs.
#
# The slow make targets (the ASan build, the firmware compiles, the fuzzers) use many cores or
# several gigabytes of memory. Two of them at once, from two terminals, two checkouts or two
# projects, can exhaust a development machine. Every such target starts its heavy command through
# this script, so a second slow run waits for the first instead of running beside it.
#
#   scripts/slow-run.sh <command> [args...]
#
# Exits with the command's status; 64 without a command; 75 when the lock stays taken (below).
#
# The lock is one file for the whole machine, so it lives outside any project:
# $SLOW_RUN_LOCK, or else ${XDG_CACHE_HOME:-$HOME/.cache}/slow-run.lock. Another project takes part
# by starting its own slow commands through the same lock file.
#
# A run that finds the lock taken says who holds it, then waits up to $SLOW_RUN_WAIT_S seconds
# (default 3600) and gives up with exit status 75 if it is still taken. A command started from
# inside a locked run (SLOW_RUN_HELD is set) runs at once: the lock is already held for it. Where
# `flock` is not installed the command runs without the lock, with a note.
set -euo pipefail

if [ "$#" -eq 0 ]; then
  echo "usage: $0 <command> [args...]" >&2
  exit 64
fi

if [ -n "${SLOW_RUN_HELD:-}" ]; then
  exec "$@"
fi
if ! command -v flock >/dev/null 2>&1; then
  echo "slow-run: flock not found, running without the machine-wide lock" >&2
  exec "$@"
fi

lock="${SLOW_RUN_LOCK:-${XDG_CACHE_HOME:-$HOME/.cache}/slow-run.lock}"
holder="$lock.holder"
wait_s="${SLOW_RUN_WAIT_S:-3600}"
mkdir -p "$(dirname "$lock")"

# The lock belongs to this shell's descriptor 9 and is released when the shell exits, however the
# command ends. The command itself does not inherit it (9>&- below), so a process it leaves behind
# cannot keep the lock.
exec 9>>"$lock"
if ! flock -n 9; then
  echo "slow-run: another slow run holds the lock ($(cat "$holder" 2>/dev/null || echo "holder unknown")); waiting up to ${wait_s} s" >&2
  if ! flock -w "$wait_s" 9; then
    echo "slow-run: the lock was still taken after ${wait_s} s, giving up" >&2
    exit 75
  fi
fi

printf '%s, in %s, since %s' "$*" "$PWD" "$(date '+%H:%M:%S')" >"$holder"

# The command runs as a child this shell waits for, so the lock is held until the command has
# ended, also when this shell is signalled: make passes a SIGTERM (from `kill` or `timeout`) to this
# shell only, which forwards it; a Ctrl-C reaches the command from the terminal itself, and this
# shell keeps waiting. Only a SIGKILL of this shell frees the lock while the command still runs.
# An asynchronous command would ignore SIGINT and read /dev/null, so both are restored for it. The
# traps are set before the command starts, so no signal falls between the two.
child=
trap '[ -z "$child" ] || kill -TERM "$child" 2>/dev/null || true' TERM HUP
trap ':' INT QUIT
(
  trap - INT QUIT
  SLOW_RUN_HELD=1 exec "$@" 9>&-
) <&0 &
child=$!
while :; do
  # A trap ends the wait early with 128 + the signal; then the command may still run.
  status=0
  wait "$child" || status=$?
  kill -0 "$child" 2>/dev/null || break
done
rm -f "$holder"
exit "$status"
