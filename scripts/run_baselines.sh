#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
mkdir -p build/logs

THREADS="${THREADS:-8}"
MODE="${1:-all}"

if [[ ! "$THREADS" =~ ^[1-9][0-9]*$ ]]; then
    echo "THREADS must be a positive integer (current value: $THREADS)" >&2
    exit 2
fi

export OMP_NUM_THREADS="$THREADS"
export OMP_DYNAMIC=FALSE
export OMP_PROC_BIND=close
export OMP_PLACES=cores

echo "Building zombie_sim with $THREADS OpenMP threads..."
g++ -std=c++17 -O3 -march=native -Wall -Wextra -fopenmp -Isrc \
    src/main.cpp src/ai/brain.cpp src/ai/perception.cpp \
    src/sim/actions.cpp src/sim/county.cpp src/sim/shelter.cpp src/sim/sim.cpp src/sim/supply.cpp \
    -o build/zombie_sim

run_baseline() {
    local name="$1"
    shift
    local log="build/logs/baseline_${name}.log"

    echo
    echo "Running $name; log: $log"
    /usr/bin/time -p ./build/zombie_sim "$@" --threads "$THREADS" 1337 2>&1 | tee "$log"
}

case "$MODE" in
    50k1d)
        run_baseline 50k_1d --population 50000 --days 1 --origin hospital --index-cases 2
        ;;
    20k7d)
        run_baseline 20k_singlecase_7d --population 20000 --days 7 --origin hospital --index-cases 1
        ;;
    20k100d)
        run_baseline 20k_100d --population 20000 --days 100 --origin hospital --index-cases 2
        ;;
    food600)
        run_baseline food600_no_outbreak_100d --population 600 --days 100 --origin hospital --no-outbreak
        ;;
    food20k30d)
        run_baseline food20k_no_outbreak_30d --population 20000 --days 30 --origin hospital --no-outbreak
        ;;
    food20k100d)
        run_baseline food20k_no_outbreak_100d --population 20000 --days 100 --origin hospital --no-outbreak
        ;;
    outbreak20k1d)
        run_baseline outbreak20k_hospital_1d --population 20000 --days 1 --origin hospital --index-cases 4
        ;;
    all)
        run_baseline 50k_1d --population 50000 --days 1 --origin hospital --index-cases 2
        run_baseline 20k_singlecase_7d --population 20000 --days 7 --origin hospital --index-cases 1
        run_baseline 20k_100d --population 20000 --days 100 --origin hospital --index-cases 2
        ;;
    *)
        echo "Usage: bash scripts/run_baselines.sh [all|50k1d|20k7d|20k100d|food600|food20k30d|food20k100d|outbreak20k1d]" >&2
        exit 2
        ;;
esac
