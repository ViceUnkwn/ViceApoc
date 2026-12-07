#!/usr/bin/env bash
# Usage: bash scripts/seed_sweep.sh [POP=3000] [DAYS=10] [SEEDS=12]
# Runs the sim over several seeds and prints mean deaths, mean zombies killed
# and any audit that is not zero. Run it before/after a change to catch swings.
set -euo pipefail
cd "$(dirname "$0")/.."
pop="${1:-3000}"; days="${2:-10}"; n="${3:-12}"
[[ -x build/zombie_sim ]] || bash scripts/build.sh
tot=0; kills=0; list=""; bad=0
for seed in $(seq 1 "$n"); do
  out=$(./build/zombie_sim --population "$pop" --days "$days" --origin hospital \
        --index-cases 4 --threads 1 "$seed" 2>&1)
  d=$(grep -E "^PEOPLE" <<<"$out" | tail -1 | sed -E 's/.*deaths ([0-9]+).*/\1/')
  k=$(grep -o "zombies killed [0-9]*" <<<"$out" | tail -1 | awk '{print $3}')
  grep -qE "audit mismatches [1-9]|accounting remainder -?[1-9]|balance delta -?[1-9]" <<<"$out" && bad=$((bad+1))
  tot=$((tot+d)); kills=$((kills+k)); list="$list $d"
done
echo "seeds $n | mean deaths $((tot/n)) | mean zombies killed $((kills/n)) | runs with a failed audit: $bad"
echo "deaths per seed:$list"
