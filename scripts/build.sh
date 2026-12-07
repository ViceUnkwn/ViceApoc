#!/usr/bin/env bash
# Plain g++ build (no cmake needed): bash scripts/build.sh
set -e
cd "$(dirname "$0")/.."
mkdir -p build
g++ -std=c++17 -O3 -fopenmp -Isrc src/ai/brain.cpp src/ai/perception.cpp src/sim/actions.cpp src/sim/county.cpp src/sim/shelter.cpp src/sim/sim.cpp src/sim/supply.cpp src/main.cpp -o build/zombie_sim
echo built build/zombie_sim
