#include "sim/supply.h"
#include <cmath>

namespace {

constexpr float UTILITY_STAFF_FOR_FULL_TREATMENT = .60f;
constexpr float UTILITY_STAFF_FOR_GRID = .40f;
constexpr float GRID_PRESSURE_FULL = .20f;
constexpr float GRID_WELL_FULL = .30f;
constexpr float TRANSPORT_STAFF_FOR_FULL = .50f;
constexpr int FARM_LOCAL_RESERVE_MEALS = 60;
constexpr int MAX_MEALS_PER_SHOPPING_TRIP = 90;
constexpr float OUTLET_RESTOCK_BELOW = .60f;

bool isOutlet(SiteType t) {
    return t == SiteType::Grocery || t == SiteType::Convenience || t == SiteType::Restaurant;
}
bool isShoppingOutlet(SiteType t) {
    return t == SiteType::Grocery || t == SiteType::Convenience;
}
float ratio(int attending, int baseline) {
    return baseline > 0 ? clamp01(static_cast<float>(attending) / static_cast<float>(baseline)) : 1.f;
}
bool siteOpen(const SupplyChain& sc, int site) {
    if (site < 0 || site >= static_cast<int>(sc.baselineAtSite.size())) return true;
    return sc.baselineAtSite[site] <= 0 || sc.attendingAtSite[site] > 0;
}

} // namespace

void initSupplyChain(World& w) {
    SupplyChain& sc = w.supply;
    sc = SupplyChain{};
    sc.enabled = true;
    sc.lastTickSeconds = w.simSeconds;
    sc.nextTickSeconds = w.simSeconds + SUPPLY_TICK_SECONDS;
    const int pop = static_cast<int>(w.startingPopulation);

    for (int i = 0; i < static_cast<int>(w.loot.size()); ++i) {
        Loot& site = w.loot[i];
        if (site.type == SiteType::Utility && sc.waterWorksSite < 0) sc.waterWorksSite = i;
        else if (isOutlet(site.type) && site.stock > 0) {
            site.supplyTargetStock = site.stock;
            sc.outletSites.push_back(i);
        } else if (site.type == SiteType::FoodWarehouse || site.type == SiteType::FoodProcessor) {
            site.supplyTargetStock = site.stock;
            sc.warehouseSites.push_back(i);
        } else if (site.type == SiteType::Farm || site.type == SiteType::PoultryFarm) {
            sc.farmSites.push_back(i);
        }
    }
    if (sc.waterWorksSite >= 0) {
        // Reservoir plus treated-water storage: three days of baseline demand.
        sc.reservoirCapacity = std::max(1800, static_cast<int>(WATER_UNITS_PER_DAY) * pop * 3);
        w.loot[sc.waterWorksSite].waterCapacity = sc.reservoirCapacity;
        w.loot[sc.waterWorksSite].waterStock = sc.reservoirCapacity;
    }

    sc.attendingAtSite.assign(w.loot.size(), 0);
    sc.baselineAtSite.assign(w.loot.size(), 0);
    for (const Survivor& s : w.sv) {
        if (!s.alive || s.inpatient || s.workSite < 0 || s.workSite >= static_cast<int>(w.loot.size())) continue;
        ++sc.baselineStaff[static_cast<int>(s.occupation)];
        ++sc.baselineAtSite[s.workSite];
    }

    std::vector<int> shopOutlets;
    for (int id : sc.outletSites)
        if (isShoppingOutlet(w.loot[id].type)) shopOutlets.push_back(id);

    // Town homes sit on the municipal system; the rest use private wells.
    for (const Household& h : w.households) {
        if (h.siteId < 0) continue;
        Loot& home = w.loot[h.siteId];
        bool municipal = false;
        for (std::size_t c = 0; c + 1 < w.communities.size(); ++c) {
            const Community& comm = w.communities[c];
            if (comm.radiusM > 0.f && dist2(home.pos, comm.center) <= comm.radiusM * comm.radiusM) {
                municipal = true;
                break;
            }
        }
        home.onMunicipalWater = municipal && sc.waterWorksSite >= 0;
        (home.onMunicipalWater ? sc.municipalHomes : sc.wellHomes).push_back(h.siteId);

        std::array<std::pair<float, int>, 3> best{{{1e30f, -1}, {1e30f, -1}, {1e30f, -1}}};
        for (int o : shopOutlets) {
            const float d = dist2(home.pos, w.loot[o].pos);
            for (int k = 0; k < 3; ++k) {
                if (d < best[k].first) {
                    for (int m = 2; m > k; --m) best[m] = best[m - 1];
                    best[k] = {d, o};
                    break;
                }
            }
        }
        for (int k = 0; k < 3; ++k) home.nearestOutlets[k] = best[k].second;
    }
}

void tickSupplyChain(World& w, std::uint64_t now) {
    SupplyChain& sc = w.supply;
    if (!sc.enabled || now < sc.nextTickSeconds) return;
    const std::uint64_t dt = now - sc.lastTickSeconds;
    sc.lastTickSeconds = now;
    sc.nextTickSeconds = now + SUPPLY_TICK_SECONDS;
    ++sc.ticks;
    if (dt == 0) return;
    const float dayFrac = static_cast<float>(dt) / static_cast<float>(SECONDS_PER_DAY);
    const int pop = static_cast<int>(w.startingPopulation);

    // Who is actually available to work and shop right now.
    sc.attendingStaff.fill(0);
    std::fill(sc.attendingAtSite.begin(), sc.attendingAtSite.end(), 0);
    std::vector<int> homeAlive(w.loot.size(), 0);
    std::vector<std::uint8_t> homeShopper(w.loot.size(), 0);
    for (const Survivor& s : w.sv) {
        if (!s.alive) continue;
        const bool calm = s.crisisState < CrisisState::Alerted &&
                          s.infection != Survivor::InfectionState::Symptomatic;
        if (s.homeSite >= 0 && s.homeSite < static_cast<int>(homeAlive.size())) {
            ++homeAlive[s.homeSite];
            if (calm && !s.inpatient && s.age >= 18) homeShopper[s.homeSite] = 1;
        }
        if (s.inpatient || s.workSite < 0 || s.workSite >= static_cast<int>(w.loot.size()) || !calm) continue;
        ++sc.attendingStaff[static_cast<int>(s.occupation)];
        ++sc.attendingAtSite[s.workSite];
    }
    auto occ = [&](Occupation o) { return static_cast<int>(o); };
    sc.utilityStaffing = ratio(sc.attendingStaff[occ(Occupation::Utilities)], sc.baselineStaff[occ(Occupation::Utilities)]);
    sc.transportStaffing = ratio(sc.attendingStaff[occ(Occupation::Transportation)], sc.baselineStaff[occ(Occupation::Transportation)]);
    sc.retailStaffing = ratio(sc.attendingStaff[occ(Occupation::Retail)], sc.baselineStaff[occ(Occupation::Retail)]);

    // The grid keeps running unattended for a while, then fails.
    if (sc.utilityStaffing >= UTILITY_STAFF_FOR_GRID)
        sc.gridPower = std::min(1.f, sc.gridPower + .5f * dayFrac);
    else
        sc.gridPower = std::max(0.f, sc.gridPower -
            dayFrac * (1.f - sc.utilityStaffing / UTILITY_STAFF_FOR_GRID) / 6.f);

    // --- Water: treatment into the reservoir, then taps and private wells.
    const int bufferPerPerson = static_cast<int>(std::lround(WATER_UNITS_PER_DAY * sc.waterBufferDays));
    if (sc.waterWorksSite >= 0) {
        Loot& reservoir = w.loot[sc.waterWorksSite];
        const float treatEff = clamp01(sc.utilityStaffing / UTILITY_STAFF_FOR_FULL_TREATMENT) * sc.gridPower;
        const int potential = static_cast<int>(pop * WATER_UNITS_PER_DAY * 1.25f * dayFrac * treatEff);
        const int treated = std::max(0, std::min(potential, sc.reservoirCapacity - reservoir.waterStock));
        reservoir.waterStock += treated;
        w.waterProduced += static_cast<std::uint64_t>(treated);
        sc.waterTreated += static_cast<std::uint64_t>(treated);

        const float pressure = clamp01(sc.gridPower / GRID_PRESSURE_FULL);
        for (int id : sc.municipalHomes) {
            Loot& home = w.loot[id];
            if (homeAlive[id] <= 0 || reservoir.waterStock <= 0) continue;
            const int deficit = homeAlive[id] * bufferPerPerson - home.waterStock;
            if (deficit <= 0) continue;
            const int give = std::min(static_cast<int>(deficit * pressure), reservoir.waterStock);
            if (give <= 0) continue;
            reservoir.waterStock -= give;
            home.waterStock += give;
            sc.tapWaterDelivered += static_cast<std::uint64_t>(give);
        }
    }
    const float wellEff = clamp01(sc.gridPower / GRID_WELL_FULL);
    const std::vector<int>& wells = sc.wellHomes;
    for (int id : wells) {
        Loot& home = w.loot[id];
        if (homeAlive[id] <= 0) continue;
        const int deficit = homeAlive[id] * bufferPerPerson - home.waterStock;
        const int give = static_cast<int>(std::max(0, deficit) * wellEff);
        if (give <= 0) continue;
        home.waterStock += give;
        w.waterProduced += static_cast<std::uint64_t>(give);
        sc.wellWaterDrawn += static_cast<std::uint64_t>(give);
    }

    // --- Food: farms and imports feed warehouses, trucks restock stores,
    // households shop. All of it needs trucking staff and some power for fuel.
    const float truckEff = clamp01(sc.transportStaffing / TRANSPORT_STAFF_FOR_FULL) * (.5f + .5f * sc.gridPower);
    double shipCap = static_cast<double>(pop) * MEALS_PER_RATION_DAY * dayFrac * truckEff;
    std::size_t rr = 0;
    for (int id : sc.farmSites) {
        Loot& farm = w.loot[id];
        int surplus = farm.stock - FARM_LOCAL_RESERVE_MEALS;
        if (surplus <= 0 || shipCap < 1.0 || sc.warehouseSites.empty()) continue;
        const int q = std::min(surplus, static_cast<int>(shipCap));
        Loot& wh = w.loot[sc.warehouseSites[rr++ % sc.warehouseSites.size()]];
        farm.stock -= q;
        wh.stock += q;
        shipCap -= q;
        sc.foodFarmShipped += static_cast<std::uint64_t>(q);
    }
    double importBudget = static_cast<double>(pop) * sc.importMealsPerPersonDay * dayFrac * truckEff;
    auto importTo = [&](Loot& dest, int target) {
        const int deficit = target - dest.stock;
        if (deficit <= 0 || importBudget < 1.0) return;
        const int q = std::min(deficit, static_cast<int>(importBudget));
        dest.stock += q;
        importBudget -= q;
        w.foodProduced += static_cast<std::uint64_t>(q); // keeps the food ledger balanced
        sc.foodImported += static_cast<std::uint64_t>(q);
    };
    for (int id : sc.warehouseSites) importTo(w.loot[id], w.loot[id].supplyTargetStock);
    if (sc.warehouseSites.empty())
        for (int id : sc.outletSites) importTo(w.loot[id], w.loot[id].supplyTargetStock);

    const std::size_t nOut = sc.outletSites.size();
    for (std::size_t k = 0; k < nOut && shipCap >= 1.0 && !sc.warehouseSites.empty(); ++k) {
        Loot& outlet = w.loot[sc.outletSites[(k + sc.ticks) % nOut]];
        if (!siteOpen(sc, outlet.id) && outlet.id >= 0) continue;
        if (outlet.stock >= static_cast<int>(outlet.supplyTargetStock * OUTLET_RESTOCK_BELOW)) continue;
        int need = outlet.supplyTargetStock - outlet.stock;
        for (int wid : sc.warehouseSites) {
            if (need <= 0 || shipCap < 1.0) break;
            Loot& wh = w.loot[wid];
            const int q = std::min({need, wh.stock, static_cast<int>(shipCap)});
            if (q <= 0) continue;
            wh.stock -= q;
            outlet.stock += q;
            need -= q;
            shipCap -= q;
            sc.foodStoreDelivered += static_cast<std::uint64_t>(q);
        }
    }

    for (const Household& h : w.households) {
        if (h.siteId < 0 || homeAlive[h.siteId] <= 0) continue;
        Loot& home = w.loot[h.siteId];
        const int people = homeAlive[h.siteId];
        const int perDay = static_cast<int>(MEALS_PER_RATION_DAY);
        if (home.stock >= people * perDay * sc.shoppingTriggerDays) continue;
        if (w.randomFor(static_cast<std::uint64_t>(h.id), now, 0x53484f5050494e47ULL) >= sc.shoppingTripChancePerTick) continue;
        if (!homeShopper[h.siteId]) { ++sc.shoppingBlockedNoShopper; continue; }
        bool bought = false;
        for (int o : home.nearestOutlets) {
            if (o < 0) continue;
            Loot& outlet = w.loot[o];
            if (outlet.stock <= 0 || !siteOpen(sc, o)) continue;
            const int want = people * perDay * sc.shoppingTargetDays - home.stock;
            const int q = std::min({want, outlet.stock, MAX_MEALS_PER_SHOPPING_TRIP});
            if (q <= 0) continue;
            outlet.stock -= q;
            home.stock += q;
            sc.foodShopped += static_cast<std::uint64_t>(q);
            ++sc.shoppingTrips;
            bought = true;
            break;
        }
        if (!bought) ++sc.shoppingBlockedNoStock;
    }
}
