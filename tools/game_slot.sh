#!/bin/bash
# game_slot.sh low|high|whole [--verified-exit] CMD...
# Runs ONE in-game command (harness run, helper script) in the single game slot:
# takes local/locks/game.lock, then the CPU lock half (run_locked.sh), runs CMD,
# then checks for a lingering player. Keep the 90 s wait unless a low-slot
# colony test requests and proves a clean exit. Never chain games in one call.
# The slot stays locked through the wait and returns the original CMD status.
set -uo pipefail
T="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; L="${MA_LOCK_DIR:-$T/../local/locks}"
part=${1:-}; shift || true
verify=no
if [[ ${1:-} == --verified-exit ]]; then verify=yes; shift; fi
[ $# -gt 0 ] || { echo "usage: game_slot.sh low|high|whole [--verified-exit] CMD..." >&2; exit 2; }
mkdir -p "$L"
exec flock --close "$L/game.lock" bash -c '
  T="$1"; part="$2"; verify="$3"; shift 3
  cursor=
  if [[ "$verify" == yes && "$part" == low ]]; then
    cursor=$(python3 "$T/game_slot_ready.py" begin "$@") || cursor=
  fi
  echo "[game-slot] start $(date -u +%H:%M:%S) pid $$: $*" >&2
  "$T/run_locked.sh" "$part" "$@"; rc=$?
  for i in $(seq 1 120); do pgrep -x OxygenNotInclud >/dev/null || break; sleep 1; done
  pgrep -x OxygenNotInclud >/dev/null; running=$?
  if [[ $running == 0 ]]; then
    echo "[game-slot] WARNING: game process still present after 120 s" >&2
  fi
  if [[ $rc != 0 || $running != 1 || -z "$cursor" ]] || ! python3 "$T/game_slot_ready.py" check "$cursor"; then
    sleep 90
  fi
  echo "[game-slot] released $(date -u +%H:%M:%S) rc=$rc" >&2
  exit $rc' game-slot "$T" "$part" "$verify" "$@"
