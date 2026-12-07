#!/usr/bin/env bash
# Usage: [JOBS=2] [START=1] bash scripts/seed_sweep.sh [POP=3000] [DAYS=10] [SEEDS=30]
# Runs the sim over several seeds and prints mean/median deaths, mean zombies
# killed, runs that crashed or produced no summary, and any failed audit.
# NOTE: results differ between devices (float/libm differences), so only
# compare sweeps run on the same machine.
set -uo pipefail
cd "$(dirname "$0")/.."
pop="${1:-3000}"; days="${2:-10}"; n="${3:-30}"; jobs="${JOBS:-1}"; start="${START:-1}"
[[ -x build/zombie_sim ]] || bash scripts/build.sh
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
export pop days tmp
seq "$start" $((start+n-1)) | xargs -P "$jobs" -I{} bash -c \
  './build/zombie_sim --population "$pop" --days "$days" --origin hospital --index-cases 4 --threads 1 {} > "$tmp/{}.out" 2>&1 || true'
tot=0; kills=0; list=(); bad=0; missing=0; ok=0
for seed in $(seq "$start" $((start+n-1))); do
  out="$tmp/$seed.out"
  d=$(grep -E "^PEOPLE" "$out" | tail -1 | sed -nE 's/.*deaths ([0-9]+).*/\1/p' || true)
  k=$(grep -o "zombies killed [0-9]*" "$out" | tail -1 | awk '{print $3}' || true)
  if [[ -z "$d" ]]; then missing=$((missing+1)); continue; fi
  k="${k:-0}"
  grep -qE "audit mismatches [1-9]|accounting remainder -?[1-9]|balance delta -?[1-9]" "$out" && bad=$((bad+1))
  tot=$((tot+d)); kills=$((kills+k)); list+=("$d"); ok=$((ok+1))
done
if (( ok == 0 )); then echo "no runs produced a summary (missing $missing)"; exit 1; fi
median=$(printf '%s\n' "${list[@]}" | sort -n | awk '{a[NR]=$1} END{print (NR%2)?a[(NR+1)/2]:int((a[NR/2]+a[NR/2+1])/2)}')
echo "seeds $ok/$n | mean deaths $((tot/ok)) | median deaths $median | mean zombies killed $((kills/ok)) | no summary: $missing | runs with a failed audit: $bad"
echo "deaths per seed: ${list[*]}"
