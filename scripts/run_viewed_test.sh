#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ $# -lt 4 ]]; then
  echo "Usage: $0 RUN_NAME POPULATION DAYS SEED [simulation options...]" >&2
  echo "Example: $0 outbreak_20k_7d 20000 7 1337 --index-cases 4" >&2
  exit 2
fi

run_name="$1"; population="$2"; days="$3"; seed="$4"; shift 4
if [[ ! "$run_name" =~ ^[A-Za-z0-9_.-]{1,100}$ ]]; then
  echo "RUN_NAME may contain only letters, numbers, dots, underscores, and dashes." >&2
  exit 2
fi
if [[ ! "$population" =~ ^[0-9]+$ || ! "$days" =~ ^[0-9]+$ || ! "$seed" =~ ^[0-9]+$ ]]; then
  echo "POPULATION, DAYS, and SEED must be non-negative integers (DAYS must be positive)." >&2
  exit 2
fi
if (( days < 1 )); then echo "DAYS must be at least 1." >&2; exit 2; fi

mkdir -p build/logs
base="build/logs/$run_name"
for suffix in .log .snapshot.jsonl .events.jsonl .timeline.jsonl; do
  if [[ -e "$base$suffix" ]]; then
    echo "Refusing to overwrite existing run bundle: $base$suffix" >&2
    echo "Choose a new RUN_NAME to preserve both tests." >&2
    exit 2
  fi
done

threads="${VICEAPOC_THREADS:-8}"
echo "Building current ViceApoc sources with $threads OpenMP threads..."
g++ -std=c++17 -O3 -march=native -Wall -Wextra -fopenmp -Isrc \
  src/main.cpp src/ai/brain.cpp src/ai/perception.cpp \
  src/sim/actions.cpp src/sim/county.cpp src/sim/shelter.cpp src/sim/sim.cpp src/sim/supply.cpp \
  -o build/zombie_sim

echo "Saving run bundle to $base.*"
export OMP_NUM_THREADS="$threads" OMP_DYNAMIC=FALSE OMP_PROC_BIND=close OMP_PLACES=cores
set +e
./build/zombie_sim --population "$population" --days "$days" --threads "$threads" \
  --origin hospital --events "$base.events.jsonl" \
  --snapshot "$base.snapshot.jsonl" --timeline "$base.timeline.jsonl" \
  "$seed" "$@" >"$base.log" 2>&1
result=$?
set -e
if (( result != 0 )); then
  echo "Simulation exited with code $result; partial logs remain in build/logs." >&2
  exit "$result"
fi
echo "Saved completed test: $base"
