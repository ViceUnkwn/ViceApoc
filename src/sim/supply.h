#pragma once
#include "core/types.h"

// Normal-life water and food flows: utility treatment and distribution, farm
// shipments, imports, warehouse-to-store deliveries and household shopping.
// Capacity follows how many workers in each occupation are still attending
// work, so the chain degrades as an outbreak empties workplaces.
inline constexpr std::uint64_t SUPPLY_TICK_SECONDS = 6 * SECONDS_PER_HOUR;

void initSupplyChain(World& w);
void tickSupplyChain(World& w, std::uint64_t now);
