#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <algorithm>
#include <numeric>
#include <cmath>
#include <limits>
#include <string>
#include <fstream>
#include <iomanip>
#include "sim/sim.h"
#ifdef _OPENMP
#include <omp.h>
#endif

// ---- scenario settings: tweak these ----
const int N_SURVIVORS = 120;
const int N_ZOMBIES   = 100;
const int N_LOOT      = 30;
constexpr float LOW_RESERVE_DAYS = 3.f;

struct Result {
    int alive = 0;
    int zombies = 0;
    int hungry = 0;
    int maxHunger = 0;
    int lowReserve = 0;
    int depletedReserve = 0;
    int thirsty = 0;
    int maxThirst = 0;
    int lowWaterReserve = 0;
    int depletedWaterReserve = 0;
    std::uint64_t foodCollected = 0;
    std::uint64_t foodEaten = 0;
    std::uint64_t carriedByAlive = 0;
    std::uint64_t carriedByDead = 0;
    std::uint64_t foodAtSites = 0;
    std::uint64_t foodAtHomes = 0, foodAtPublicSites = 0, foodAtProducers = 0;
    std::uint64_t seedAtSites = 0;
    std::uint64_t feedAtSites = 0;
    double seedUseRemainderAtSites = 0.0;
    double feedUseRemainderAtSites = 0.0;
    std::uint64_t seedCarryByAlive = 0, seedCarryByDead = 0;
    std::uint64_t feedCarryByAlive = 0, feedCarryByDead = 0;
    std::uint64_t waterCarriedByAlive = 0;
    std::uint64_t waterCarriedByDead = 0;
    std::uint64_t waterAtSites = 0;
    std::uint64_t waterAtHomes = 0, waterAtWells = 0, waterAtUtilities = 0, waterAtOtherSites = 0;
    std::uint64_t waterCollected = 0;
    std::uint64_t waterDrunk = 0;
    std::uint64_t waterProduced = 0;
    std::uint64_t waterDrunkFromCarry = 0;
    std::uint64_t waterDrunkAtHome = 0;
    std::uint64_t waterDrunkAtSite = 0;
    std::uint64_t farmSeedUnitsConsumed = 0;
    std::uint64_t farmFeedUnitsConsumed = 0;
    std::uint64_t farmSeedsCollected = 0, farmFeedCollected = 0;
    std::uint64_t farmSeedsDelivered = 0, farmFeedDelivered = 0;
    int infected = 0;
    int symptomatic = 0;
    int pendingReanimations = 0;
    double meanHunger = 0.0;
    double meanThirst = 0.0;
    double meanReserveDays = 0.0;
    double meanHydrationReserveDays = 0.0;
    double meanHp = 0.0;
    double meanFatigue = 0.0;
    double meanStress = 0.0;
    double meanMorale = 0.0;
    std::uint64_t bites = 0;
    std::uint64_t infections = 0;
    std::uint64_t reanimations = 0;
    std::uint64_t resourceConflicts = 0;
    std::uint64_t foodProduced = 0;
    std::array<std::uint64_t, static_cast<int>(Survivor::DeathCause::COUNT)> deaths{};
};

static Result summarize(const World& w) {
    Result r;
    std::uint64_t living = 0;
    for (const Survivor& s : w.sv) {
        if (s.alive) {
            r.alive++;
            r.meanHunger += s.n.hunger;
            r.meanThirst += s.n.thirst;
            r.meanReserveDays += s.nutritionReserveDays;
            r.meanHydrationReserveDays += s.hydrationReserveDays;
            r.meanHp += s.hp;
            r.meanFatigue += s.n.fatigue;
            r.meanStress += s.n.stress;
            r.meanMorale += s.n.morale;
            living++;
            r.carriedByAlive += static_cast<std::uint64_t>(std::max(0, s.food));
            r.waterCarriedByAlive += static_cast<std::uint64_t>(std::max(0, s.water));
            r.seedCarryByAlive += static_cast<std::uint64_t>(std::max(0, s.seedItems));
            r.feedCarryByAlive += static_cast<std::uint64_t>(std::max(0, s.feedItems));
            if (s.n.hunger >= 0.7f) r.hungry++;
            if (s.n.hunger >= 1.f) r.maxHunger++;
            if (s.nutritionReserveDays <= LOW_RESERVE_DAYS) r.lowReserve++;
            if (s.nutritionReserveDays <= 0.f) r.depletedReserve++;
            if (s.n.thirst >= 0.7f) r.thirsty++;
            if (s.n.thirst >= 1.f) r.maxThirst++;
            if (s.hydrationReserveDays <= WATER_RESERVE_MIN_DAYS) r.lowWaterReserve++;
            if (s.hydrationReserveDays <= 0.f) r.depletedWaterReserve++;
            if (s.infection != Survivor::InfectionState::None) r.infected++;
            if (s.infection == Survivor::InfectionState::Symptomatic) r.symptomatic++;
        } else {
            r.carriedByDead += static_cast<std::uint64_t>(std::max(0, s.food));
            r.waterCarriedByDead += static_cast<std::uint64_t>(std::max(0, s.water));
            r.seedCarryByDead += static_cast<std::uint64_t>(std::max(0, s.seedItems));
            r.feedCarryByDead += static_cast<std::uint64_t>(std::max(0, s.feedItems));
        }
    }
    if (living) {
        r.meanHunger /= living;
        r.meanThirst /= living;
        r.meanReserveDays /= living;
        r.meanHydrationReserveDays /= living;
        r.meanHp /= living;
        r.meanFatigue /= living;
        r.meanStress /= living;
        r.meanMorale /= living;
    }
    for (const Zombie& z : w.zb) r.zombies += z.alive;
    for (const Loot& l : w.loot) {
        const std::uint64_t foodStock = static_cast<std::uint64_t>(std::max(0, l.stock));
        const std::uint64_t waterStock = static_cast<std::uint64_t>(std::max(0, l.waterStock));
        r.foodAtSites += foodStock;
        r.waterAtSites += waterStock;
        if (l.type == SiteType::Home) r.foodAtHomes += foodStock;
        else if (l.type == SiteType::Farm || l.type == SiteType::PoultryFarm ||
                 l.type == SiteType::FoodProcessor || l.type == SiteType::FoodWarehouse)
            r.foodAtProducers += foodStock;
        else r.foodAtPublicSites += foodStock;
        if (l.type == SiteType::Home) r.waterAtHomes += waterStock;
        else if (l.type == SiteType::WaterSource) r.waterAtWells += waterStock;
        else if (l.type == SiteType::Utility) r.waterAtUtilities += waterStock;
        else r.waterAtOtherSites += waterStock;
        r.seedAtSites += static_cast<std::uint64_t>(std::max(0, l.seedStock));
        r.feedAtSites += static_cast<std::uint64_t>(std::max(0, l.feedStock));
        r.seedUseRemainderAtSites += l.seedUseRemainder;
        r.feedUseRemainderAtSites += l.feedUseRemainder;
    }
    r.foodCollected = w.foodCollected;
    r.foodEaten = w.foodEaten;
    r.waterCollected = w.waterCollected;
    r.waterDrunk = w.waterDrunk;
    r.waterProduced = w.waterProduced;
    r.waterDrunkFromCarry = w.waterDrunkFromCarry;
    r.waterDrunkAtHome = w.waterDrunkAtHome;
    r.waterDrunkAtSite = w.waterDrunkAtSite;
    r.farmSeedUnitsConsumed = w.farmSeedUnitsConsumed;
    r.farmFeedUnitsConsumed = w.farmFeedUnitsConsumed;
    r.farmSeedsCollected = w.farmSeedsCollected;
    r.farmFeedCollected = w.farmFeedCollected;
    r.farmSeedsDelivered = w.farmSeedsDelivered;
    r.farmFeedDelivered = w.farmFeedDelivered;
    r.bites = w.bites;
    r.infections = w.infections;
    r.reanimations = w.reanimations;
    r.pendingReanimations = static_cast<int>(w.turning.size());
    r.resourceConflicts = w.resourceConflicts;
    r.foodProduced = w.foodProduced;
    r.deaths = w.survivorDeaths;
    return r;
}

static void printScheduleMetrics(const char* label, const ScheduleMetrics& metrics) {
    std::printf("SCHED %-8s queued", label);
    for (int i = 0; i < N_WAKE_REASONS; ++i)
        std::printf(" %s=%llu", WAKE_REASON_NAME[i],
                    static_cast<unsigned long long>(metrics.queued[i]));
    std::printf(" | coalesced");
    for (int i = 0; i < N_WAKE_REASONS; ++i)
        std::printf(" %s=%llu", WAKE_REASON_NAME[i],
                    static_cast<unsigned long long>(metrics.coalesced[i]));
    std::printf(" | superseded=%llu stale-discarded=%llu compactions=%llu max-queue=%zu\n",
                static_cast<unsigned long long>(std::accumulate(
                    metrics.superseded.begin(), metrics.superseded.end(), std::uint64_t{0})),
                static_cast<unsigned long long>(metrics.staleEventsDiscarded),
                static_cast<unsigned long long>(metrics.queueCompactions), metrics.maxQueueDepth);
}

static void printPhaseTimings(const PhaseTimings& timings) {
    constexpr double nsToMs = 1.0 / 1'000'000.0;
    std::printf("PHASE ms cumulative: world-maintenance %.1f | survivor-state %.1f | survivor-AI %.1f | survivor-resolve %.1f | zombie-AI %.1f | zombie-resolve %.1f\n",
                timings.worldMaintenanceNs * nsToMs,
                timings.survivorStateNs * nsToMs,
                timings.survivorDecisionNs * nsToMs,
                timings.survivorResolveNs * nsToMs,
                timings.zombieDecisionNs * nsToMs,
                timings.zombieResolveNs * nsToMs);
}

static void printKnowledgeMetrics(const World& w) {
    std::uint64_t knownTotal = 0, knownFoodTotal = 0, knownWaterTotal = 0, bondTotal = 0;
    std::size_t knownMax = 0, knownFoodMax = 0, knownWaterMax = 0, bondMax = 0;
    std::uint64_t livingBondTotal = 0, familyEdges = 0, friendEdges = 0;
    std::uint64_t relativeEdges = 0, extendedKinEdges = 0, partnerEdges = 0, parentEdges = 0;
    std::uint64_t siblingEdges = 0, roommateEdges = 0;
    std::uint64_t coworkerEdges = 0, classmateEdges = 0, neighborEdges = 0;
    std::uint64_t acquaintanceOnlyEdges = 0, trustedEdges = 0, strainedEdges = 0;
    double familiarityTotal = 0.0, trustTotal = 0.0, closenessTotal = 0.0;
    double fearTotal = 0.0, resentmentTotal = 0.0, obligationTotal = 0.0;
    constexpr std::uint16_t establishedTieFlags = RelationshipFamily | RelationshipFriend |
        RelationshipCoworker | RelationshipNeighbor | RelationshipClassmate |
        RelationshipPartner | RelationshipParent | RelationshipChild |
        RelationshipSibling | RelationshipRoommate | RelationshipRelative |
        RelationshipExtendedKin;
    for (const Survivor& s : w.sv) {
        knownTotal += s.knownLoot.size();
        knownFoodTotal += s.knownFoodSites.size();
        knownWaterTotal += s.knownWaterSites.size();
        bondTotal += s.bonds.size();
        if (s.alive) livingBondTotal += s.bonds.size();
        knownMax = std::max(knownMax, s.knownLoot.size());
        knownFoodMax = std::max(knownFoodMax, s.knownFoodSites.size());
        knownWaterMax = std::max(knownWaterMax, s.knownWaterSites.size());
        bondMax = std::max(bondMax, s.bonds.size());
        for (const Bond& bond : s.bonds) {
            familyEdges += (bond.flags & RelationshipFamily) != 0;
            friendEdges += (bond.flags & RelationshipFriend) != 0;
            relativeEdges += (bond.flags & RelationshipRelative) != 0;
            extendedKinEdges += (bond.flags & RelationshipExtendedKin) != 0;
            partnerEdges += (bond.flags & RelationshipPartner) != 0;
            parentEdges += (bond.flags & (RelationshipParent | RelationshipChild)) != 0;
            siblingEdges += (bond.flags & RelationshipSibling) != 0;
            roommateEdges += (bond.flags & RelationshipRoommate) != 0;
            coworkerEdges += (bond.flags & RelationshipCoworker) != 0;
            classmateEdges += (bond.flags & RelationshipClassmate) != 0;
            neighborEdges += (bond.flags & RelationshipNeighbor) != 0;
            acquaintanceOnlyEdges += (bond.flags & RelationshipAcquaintance) != 0 &&
                (bond.flags & establishedTieFlags) == 0;
            trustedEdges += bond.trust >= .65f && bond.closeness >= .25f;
            strainedEdges += bond.resentment >= .5f;
            familiarityTotal += bond.familiarity;
            trustTotal += bond.trust;
            closenessTotal += bond.closeness;
            fearTotal += bond.fear;
            resentmentTotal += bond.resentment;
            obligationTotal += bond.obligation;
        }
    }
    const double people = w.sv.empty() ? 1.0 : static_cast<double>(w.sv.size());
    std::printf("KNOWLEDGE known-sites total=%llu avg=%.1f max=%zu | relationships total=%llu avg=%.1f max=%zu | gossip calls=%llu site-additions=%llu | new contact edges=%llu\n",
                static_cast<unsigned long long>(knownTotal), knownTotal / people, knownMax,
                static_cast<unsigned long long>(bondTotal), bondTotal / people, bondMax,
                static_cast<unsigned long long>(w.knowledgeShareCalls),
                static_cast<unsigned long long>(w.knowledgeItemsTransferred),
                static_cast<unsigned long long>(w.contactRelationshipsFormed));
    std::printf("RESOURCE MAP dedicated food sites avg/max %.1f/%zu | water infrastructure sites avg/max %.1f/%zu\n",
                knownFoodTotal / people, knownFoodMax,
                knownWaterTotal / people, knownWaterMax);
    const double edges = bondTotal == 0 ? 1.0 : static_cast<double>(bondTotal);
    std::printf("RELATIONSHIPS directed=%llu living=%llu | family=%llu (relative=%llu extended-kin=%llu partner=%llu parent/child=%llu sibling=%llu roommate=%llu) | friend=%llu coworker=%llu classmate=%llu neighbor=%llu acquaintance-only=%llu | trusted=%llu strained=%llu | mean familiarity/trust/closeness/fear/resentment/obligation=%.3f/%.3f/%.3f/%.3f/%.3f/%.3f\n",
                static_cast<unsigned long long>(bondTotal),
                static_cast<unsigned long long>(livingBondTotal),
                static_cast<unsigned long long>(familyEdges),
                static_cast<unsigned long long>(relativeEdges),
                static_cast<unsigned long long>(extendedKinEdges),
                static_cast<unsigned long long>(partnerEdges),
                static_cast<unsigned long long>(parentEdges),
                static_cast<unsigned long long>(siblingEdges),
                static_cast<unsigned long long>(roommateEdges),
                static_cast<unsigned long long>(friendEdges),
                static_cast<unsigned long long>(coworkerEdges),
                static_cast<unsigned long long>(classmateEdges),
                static_cast<unsigned long long>(neighborEdges),
                static_cast<unsigned long long>(acquaintanceOnlyEdges),
                static_cast<unsigned long long>(trustedEdges),
                static_cast<unsigned long long>(strainedEdges),
                familiarityTotal / edges, trustTotal / edges, closenessTotal / edges,
                fearTotal / edges, resentmentTotal / edges, obligationTotal / edges);
    std::printf("EVENTS total=%llu in-memory=%zu older-overwritten=%llu entities=%zu\n",
                static_cast<unsigned long long>(w.totalEventsRecorded), w.eventHistory.size(),
                static_cast<unsigned long long>(w.totalEventsRecorded - w.eventHistory.size()),
                w.entities.size());
}

static const char* eventKindName(World::EventKind kind) {
    const int index = static_cast<int>(kind);
    return index >= 0 && index < static_cast<int>(World::EventKind::COUNT)
        ? World::EVENT_KIND_NAME[index] : "unknown";
}

static const char* entityKindName(EntityKind kind) {
    const int index = static_cast<int>(kind);
    return index >= 0 && index < 3 ? ENTITY_KIND_NAME[index] : "unknown";
}

static void writeEventRecord(std::ostream& out, const World::Event& event) {
    out << "{\"record\":\"event\",\"seq\":" << event.sequence
        << ",\"time\":" << event.simSeconds
        << ",\"type\":\"" << eventKindName(event.kind) << "\""
        << ",\"actor\":" << event.actor.value
        << ",\"target\":" << event.target.value
        << ",\"x\":" << event.pos.x << ",\"y\":" << event.pos.y
        << ",\"z\":" << event.pos.z << ",\"value\":" << event.value
        << ",\"detail\":" << static_cast<unsigned>(event.detail) << "}\n";
}

static bool writeEventsJsonl(const World& w, const char* path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << std::setprecision(9)
        << "{\"record\":\"header\",\"schema\":4,\"seed\":" << w.seed
        << ",\"sim_seconds\":" << w.simSeconds
        << ",\"entity_count\":" << w.entities.size()
        << ",\"total_events\":" << w.totalEventsRecorded
        << ",\"retained_events\":" << w.eventHistory.size()
        << ",\"older_events_omitted\":"
        << (w.totalEventsRecorded - w.eventHistory.size()) << "}\n";
    for (const EntityRecord& entity : w.entities.all()) {
        out << "{\"record\":\"entity\",\"id\":" << entity.id.value
            << ",\"kind\":\"" << entityKindName(entity.kind) << "\""
            << ",\"component_index\":" << entity.componentIndex << "}\n";
    }
    for (std::size_t i = 0; i < w.eventHistory.size(); ++i) {
        const World::Event* event = w.recentEvent(i);
        if (!event) continue;
        writeEventRecord(out, *event);
    }
    return static_cast<bool>(out);
}

static const char* lifeStatusName(LifeStatus status) {
    switch (status) {
    case LifeStatus::Employed: return "employed";
    case LifeStatus::Student: return "student";
    case LifeStatus::Retired: return "retired";
    case LifeStatus::Caregiver: return "caregiver";
    case LifeStatus::Unemployed: return "unemployed";
    case LifeStatus::UnableToWork: return "unable_to_work";
    default: return "unknown";
    }
}

static const char* infectionStateName(Survivor::InfectionState state) {
    switch (state) {
    case Survivor::InfectionState::None: return "none";
    case Survivor::InfectionState::Incubating: return "incubating";
    case Survivor::InfectionState::Symptomatic: return "symptomatic";
    }
    return "unknown";
}

static const char* deathCauseName(Survivor::DeathCause cause) {
    switch (cause) {
    case Survivor::DeathCause::Starvation: return "starvation";
    case Survivor::DeathCause::Zombie: return "zombie";
    case Survivor::DeathCause::Infection: return "infection";
    case Survivor::DeathCause::Other: return "other";
    case Survivor::DeathCause::Dehydration: return "dehydration";
    default: return "unknown";
    }
}

static void writeJsonString(std::ostream& out, const std::string& value) {
    out.put('"');
    for (unsigned char c : value) {
        switch (c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\b': out << "\\b"; break;
        case '\f': out << "\\f"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (c < 0x20) out << ' ';
            else out.put(static_cast<char>(c));
            break;
        }
    }
    out.put('"');
}

static std::uint64_t siteEntityId(const World& w, int siteIndex) {
    return siteIndex >= 0 && siteIndex < static_cast<int>(w.loot.size())
        ? w.loot[siteIndex].entity.value : 0;
}

static void writeHouseholdRoles(std::ostream& out, std::uint16_t roles) {
    constexpr std::uint16_t flags[] = {
        HouseholdRoleSingle, HouseholdRoleHead, HouseholdRolePartner, HouseholdRoleParent,
        HouseholdRoleChild, HouseholdRoleSibling, HouseholdRoleRoommate, HouseholdRoleRelative};
    constexpr const char* names[] = {
        "single", "head", "partner", "parent", "child", "sibling", "roommate", "relative"};
    out << '[';
    bool first = true;
    for (std::size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
        if ((roles & flags[i]) == 0) continue;
        if (!first) out << ',';
        writeJsonString(out, names[i]);
        first = false;
    }
    out << ']';
}

static void writeRelationshipFlags(std::ostream& out, std::uint16_t flags) {
    constexpr std::uint16_t bits[] = {
        RelationshipFamily, RelationshipFriend, RelationshipCoworker, RelationshipNeighbor,
        RelationshipClassmate, RelationshipAcquaintance, RelationshipPartner, RelationshipParent,
        RelationshipChild, RelationshipSibling, RelationshipRoommate, RelationshipRelative,
        RelationshipExtendedKin};
    constexpr const char* names[] = {
        "family", "friend", "coworker", "neighbor", "classmate", "acquaintance",
        "partner", "parent", "child", "sibling", "roommate", "relative", "extended-kin"};
    out << '[';
    bool first = true;
    for (std::size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); ++i) {
        if ((flags & bits[i]) == 0) continue;
        if (!first) out << ',';
        writeJsonString(out, names[i]);
        first = false;
    }
    out << ']';
}

static bool writeWorldSnapshotJsonl(const World& w, const char* path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << std::setprecision(9)
        << "{\"record\":\"header\",\"schema\":6,\"seed\":" << w.seed
        << ",\"sim_seconds\":" << w.simSeconds
        << ",\"world_width_m\":" << WORLD_WIDTH_M
        << ",\"world_height_m\":" << WORLD_HEIGHT_M
        << ",\"map_source\":\"procedural_schematic\",\"coordinate_system\":\"local_metric_m\""
        << ",\"boundary_type\":\"equal_area_square_placeholder\""
        << ",\"entity_count\":" << w.entities.size()
        << ",\"road_nodes\":" << w.roadNodes.size()
        << ",\"road_segments\":" << w.roads.size()
        << ",\"survivors\":" << w.sv.size()
        << ",\"zombies\":" << w.zb.size()
        << ",\"sites\":" << w.loot.size()
        << ",\"water_produced\":" << w.waterProduced
        << ",\"water_drunk\":" << w.waterDrunk << "}\n";

    for (const RoadNode& node : w.roadNodes)
        out << "{\"record\":\"road_node\",\"id\":" << node.id
            << ",\"x\":" << node.pos.x << ",\"y\":" << node.pos.y << ",\"z\":" << node.pos.z
            << ",\"degree\":" << node.degree << "}\n";
    for (const Road& road : w.roads) {
        out << "{\"record\":\"road\",\"id\":" << road.id
            << ",\"node_a\":" << road.nodeA << ",\"node_b\":" << road.nodeB
            << ",\"name\":";
        writeJsonString(out, road.name);
        out << ",\"class\":" << static_cast<int>(road.classId)
            << ",\"paved\":" << (road.paved ? "true" : "false")
            << ",\"width_m\":" << road.widthM
            << ",\"speed_limit_kph\":" << static_cast<int>(road.speedLimitKph)
            << ",\"ax\":" << road.a.x << ",\"ay\":" << road.a.y << ",\"az\":" << road.a.z
            << ",\"bx\":" << road.b.x << ",\"by\":" << road.b.y << ",\"bz\":" << road.b.z << "}\n";
    }
    for (const Community& community : w.communities) {
        out << "{\"record\":\"community\",\"name\":";
        writeJsonString(out, community.name);
        out << ",\"x\":" << community.center.x << ",\"y\":" << community.center.y
            << ",\"population\":" << community.population
            << ",\"radius_m\":" << community.radiusM << "}\n";
    }
    for (const Loot& site : w.loot) {
        out << "{\"record\":\"site\",\"id\":" << site.entity.value
            << ",\"pool_index\":" << site.id << ",\"type\":\""
            << SITE_TYPE_NAME[static_cast<int>(site.type)] << "\",\"name\":";
        writeJsonString(out, site.name);
        out << ",\"x\":" << site.pos.x << ",\"y\":" << site.pos.y << ",\"z\":" << site.pos.z
            << ",\"entrance_x\":" << site.entrancePos.x << ",\"entrance_y\":" << site.entrancePos.y
            << ",\"stock\":" << site.stock << ",\"water_stock\":" << site.waterStock
            << ",\"water_capacity\":" << site.waterCapacity
            << ",\"daily_water_replenishment\":" << site.dailyWaterReplenishment
            << ",\"seed_stock\":" << site.seedStock << ",\"feed_stock\":" << site.feedStock
            << ",\"seed_use_remainder\":" << site.seedUseRemainder
            << ",\"feed_use_remainder\":" << site.feedUseRemainder
            << ",\"medical_stock\":" << site.medicalStock
            << ",\"fuel_stock\":" << site.fuelStock << ",\"tool_stock\":" << site.toolStock
            << ",\"weapon_stock\":" << site.weaponStock
            << ",\"ammunition_stock\":" << site.ammunitionStock
            << ",\"building_material_stock\":" << site.buildingMaterialStock
            << ",\"livestock\":" << site.livestock
            << ",\"daily_food_production\":" << site.dailyFoodProduction
            << ",\"staffed_work_seconds\":" << site.staffedWorkSeconds
            << ",\"employees\":" << site.employees << ",\"capacity\":" << site.capacity
            << ",\"floor_count\":" << static_cast<int>(site.floorCount)
            << ",\"bed_count\":" << site.bedCount
            << ",\"footprint_width_m\":" << site.footprintWidthM
            << ",\"footprint_depth_m\":" << site.footprintDepthM
            << ",\"rotation_deg\":" << site.rotationDeg
            << ",\"height_m\":" << static_cast<float>(site.floorCount) * FLOOR_HEIGHT_M
            << ",\"road_access_segment_id\":" << site.roadAccessSegmentId
            << ",\"road_access_x\":" << site.roadAccessPos.x
            << ",\"road_access_y\":" << site.roadAccessPos.y
            << ",\"road_access_distance_m\":" << site.roadAccessDistanceM
            << ",\"household_id\":" << site.householdId << "}\n";
    }
    for (const Household& household : w.households) {
        out << "{\"record\":\"household\",\"id\":" << household.id
            << ",\"site\":" << siteEntityId(w, household.siteId)
            << ",\"prepper\":" << (household.prepper ? "true" : "false")
            << ",\"head\":";
        const std::uint64_t headId = household.headMember >= 0 &&
            household.headMember < static_cast<int>(w.sv.size())
            ? w.sv[household.headMember].entity.value : 0;
        out << headId << ",\"members\":[";
        for (std::size_t i = 0; i < household.members.size(); ++i) {
            if (i) out << ',';
            const int member = household.members[i];
            out << (member >= 0 && member < static_cast<int>(w.sv.size())
                ? w.sv[member].entity.value : 0);
        }
        out << "]}\n";
    }
    for (const Survivor& s : w.sv) {
        out << "{\"record\":\"survivor\",\"id\":" << s.entity.value
            << ",\"pool_index\":" << s.id
            << ",\"x\":" << s.pos.x << ",\"y\":" << s.pos.y << ",\"z\":" << s.pos.z
            << ",\"road_segment_hint\":" << s.roadSegmentHint
            << ",\"alive\":" << (s.alive ? "true" : "false")
            << ",\"hp\":" << s.hp << ",\"age\":" << static_cast<int>(s.age)
            << ",\"life_status\":\"" << lifeStatusName(s.lifeStatus) << "\""
            << ",\"occupation\":\"" << OCCUPATION_NAME[static_cast<int>(s.occupation)] << "\""
            << ",\"household_id\":" << s.householdId << ",\"household_roles\":";
        writeHouseholdRoles(out, s.householdRoles);
        out << ",\"home_site\":" << siteEntityId(w, s.homeSite)
            << ",\"work_site\":" << siteEntityId(w, s.workSite)
            << ",\"building\":" << siteEntityId(w, s.buildingSite)
            << ",\"floor\":" << static_cast<int>(s.floor)
            << ",\"inpatient\":" << (s.inpatient ? "true" : "false")
            << ",\"hunger\":" << s.n.hunger << ",\"thirst\":" << s.n.thirst
            << ",\"fatigue\":" << s.n.fatigue
            << ",\"stress\":" << s.n.stress << ",\"morale\":" << s.n.morale
            << ",\"outbreak_awareness\":" << s.outbreakAwareness
            << ",\"crisis_state\":\"" << CRISIS_STATE_NAME[static_cast<std::size_t>(s.crisisState)] << "\""
            << ",\"crisis_evacuating\":" << (s.crisisEvacuating ? "true" : "false")
            << ",\"outbreak_evidence_mask\":" << s.outbreakEvidence
            << ",\"outbreak_evidence_count\":" << s.outbreakEvidenceCount
            << ",\"outbreak_evidence\":[";
        bool firstEvidence = true;
        for (std::size_t evidence = 0; evidence < N_CRISIS_EVIDENCE; ++evidence) {
            if (!(s.outbreakEvidence & CRISIS_EVIDENCE_BITS[evidence])) continue;
            if (!firstEvidence) out << ',';
            out << '\"' << CRISIS_EVIDENCE_NAME[evidence] << '\"';
            firstEvidence = false;
        }
        out << "],\"outbreak_knowledge_mask\":" << static_cast<unsigned>(s.outbreakKnowledge)
            << ",\"outbreak_knowledge\":[";
        bool firstFact = true;
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (!(s.outbreakKnowledge & OUTBREAK_FACT_BITS[fact])) continue;
            if (!firstFact) out << ',';
            out << '\"' << OUTBREAK_FACT_NAME[fact] << '\"';
            firstFact = false;
        }
        out << "],\"outbreak_knowledge_sources\":[";
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (fact) out << ',';
            out << s.outbreakKnowledgeSources[fact].value;
        }
        out << "],\"outbreak_rumor_mask\":" << static_cast<unsigned>(s.outbreakRumors)
            << ",\"outbreak_rumors\":[";
        bool firstRumor = true;
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (!(s.outbreakRumors & OUTBREAK_FACT_BITS[fact])) continue;
            if (!firstRumor) out << ',';
            out << '\"' << OUTBREAK_FACT_NAME[fact] << '\"';
            firstRumor = false;
        }
        out << "],\"outbreak_rumor_sources\":[";
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (fact) out << ',';
            out << s.outbreakRumorSources[fact].value;
        }
        out << "],\"outbreak_rumor_lineage_sources\":[";
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (fact) out << ',';
            out << s.outbreakRumorLineageSources[fact].value;
        }
        out << "],\"outbreak_rumor_corroborators\":[";
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (fact) out << ',';
            out << '[' << s.outbreakRumorCorroborators[fact][0].value << ','
                << s.outbreakRumorCorroborators[fact][1].value << ']';
        }
        out << "],\"outbreak_rumor_corroboration_counts\":[";
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (fact) out << ',';
            out << static_cast<unsigned>(s.outbreakRumorCorroborationCounts[fact]);
        }
        out << "],\"outbreak_fact_confidence\":[";
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (fact) out << ',';
            out << s.outbreakFactConfidence[fact];
        }
        out << "],\"witnessed_bites\":[";
        bool firstBiteMemory = true;
        for (const BiteWitnessMemory& memory : s.witnessedBites) {
            if (!memory.victim) continue;
            if (!firstBiteMemory) out << ',';
            out << "{\"victim\":" << memory.victim.value
                << ",\"seen_seconds\":" << memory.seenSeconds << '}';
            firstBiteMemory = false;
        }
        out << "],\"last_outbreak_evidence_seconds\":" << s.lastOutbreakEvidenceSeconds
            << ",\"last_outbreak_evidence_source\":" << s.lastOutbreakEvidenceSource.value
            << ",\"food\":" << s.food << ",\"water\":" << s.water
            << ",\"seed_items\":" << s.seedItems << ",\"feed_items\":" << s.feedItems
            << ",\"reserve_days\":" << s.nutritionReserveDays
            << ",\"hydration_reserve_days\":" << s.hydrationReserveDays
            << ",\"weapon\":\"" << WEAPON_KIND_NAME[static_cast<int>(s.weapon)] << "\""
            << ",\"ammunition\":" << s.ammunition
            << ",\"medical_items\":" << s.medicalItems << ",\"tool_items\":" << s.toolItems
            << ",\"food_target_site\":" << siteEntityId(w, s.foodTargetSite)
            << ",\"food_failed_site\":" << siteEntityId(w, s.foodFailedSite)
            << ",\"water_target_site\":" << siteEntityId(w, s.waterTargetSite)
            << ",\"farm_input_target_site\":" << siteEntityId(w, s.farmInputTargetSite)
            << ",\"action\":\"" << ACTION_NAME[static_cast<int>(s.cur)] << "\""
            << ",\"infection\":\"" << infectionStateName(s.infection) << "\""
            << ",\"infection_seconds_remaining\":" << s.infectionSecondsRemaining
            << ",\"bite_severity\":" << s.biteSeverity
            << ",\"last_bite_seconds\":" << s.lastBiteSeconds
            << ",\"last_bite_source\":" << s.lastBiteSource.value
            << ",\"hiding_wound\":" << (s.hidingWound ? "true" : "false")
            << ",\"index_case\":" << (s.indexCase ? "true" : "false")
            << ",\"death_cause\":\"" << deathCauseName(s.deathCause) << "\""
            << ",\"last_update_seconds\":" << s.lastUpdateSeconds
            << ",\"next_update_seconds\":" << s.nextUpdateSeconds
            << ",\"known_sites\":[";
        for (std::size_t i = 0; i < s.knownLoot.size(); ++i) {
            if (i) out << ',';
            out << siteEntityId(w, s.knownLoot[i]);
        }
        out << "],\"known_food_sites\":[";
        for (std::size_t i = 0; i < s.knownFoodSites.size(); ++i) {
            if (i) out << ',';
            out << siteEntityId(w, s.knownFoodSites[i]);
        }
        out << "],\"known_water_sites\":[";
        for (std::size_t i = 0; i < s.knownWaterSites.size(); ++i) {
            if (i) out << ',';
            out << siteEntityId(w, s.knownWaterSites[i]);
        }
        out << "],\"traits\":{\"courage\":" << s.t.courage << ",\"empathy\":" << s.t.empathy
            << ",\"aggression\":" << s.t.aggression << ",\"caution\":" << s.t.caution
            << ",\"sociability\":" << s.t.sociability << ",\"greed\":" << s.t.greed
            << ",\"fitness\":" << s.t.fitness << ",\"awareness\":" << s.t.awareness << '}'
            << ",\"skills\":{";
        for (int skill = 0; skill < N_SKILLS; ++skill) {
            if (skill) out << ',';
            writeJsonString(out, SKILL_NAME[skill]);
            out << ':' << s.skills[skill];
        }
        out << "}}\n";
        for (const Bond& bond : s.bonds) {
            // Relationship edges are directional, so each survivor exports its
            // own state and role flags for the other person.
            out << "{\"record\":\"relationship\",\"from\":" << s.entity.value
                << ",\"to\":" << bond.other.value << ",\"flags\":" << bond.flags
                << ",\"types\":";
            writeRelationshipFlags(out, bond.flags);
            out << ",\"formed_seconds\":" << bond.formedSeconds
                << ",\"familiarity\":" << bond.familiarity << ",\"closeness\":" << bond.closeness
                << ",\"trust\":" << bond.trust << ",\"respect\":" << bond.respect
                << ",\"fear\":" << bond.fear << ",\"resentment\":" << bond.resentment
                << ",\"obligation\":" << bond.obligation
                << ",\"last_interaction\":" << bond.lastInteractionSeconds
                << ",\"interaction_count\":" << bond.interactionCount << "}\n";
        }
    }
    for (const Zombie& z : w.zb)
        out << "{\"record\":\"zombie\",\"id\":" << z.entity.value
            << ",\"pool_index\":" << z.id << ",\"x\":" << z.pos.x << ",\"y\":" << z.pos.y
            << ",\"z\":" << z.pos.z << ",\"alive\":" << (z.alive ? "true" : "false")
            << ",\"hp\":" << z.hp << ",\"type\":\"" << ZTYPE_NAME[static_cast<int>(z.type)]
            << "\",\"action\":\"" << ZACTION_NAME[static_cast<int>(z.cur)] << "\""
            << ",\"building\":" << siteEntityId(w, z.buildingSite)
            << ",\"floor\":" << static_cast<int>(z.floor)
            << ",\"last_attack_attempt_seconds\":" << z.lastAttackAttemptSeconds
            << ",\"frenzy\":" << z.frenzy << ",\"target_x\":" << z.target.x
            << ",\"target_y\":" << z.target.y << ",\"has_target\":" << (z.hasTarget ? "true" : "false")
            << ",\"traits\":{\"speed\":" << z.t.speed << ",\"sight\":" << z.t.sight
            << ",\"hearing\":" << z.t.hearing << ",\"aggression\":" << z.t.aggression
            << ",\"persistence\":" << z.t.persistence << ",\"herd\":" << z.t.herd << "}}\n";
    return static_cast<bool>(out);
}

// Smaller static-world export for map tooling and the future native renderer.
// Full character state and relationship edges remain in --snapshot output.
static bool writeCountyMapJsonl(const World& w, const char* path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << std::setprecision(9)
        << "{\"record\":\"header\",\"schema\":1,\"seed\":" << w.seed
        << ",\"map_source\":\"procedural_schematic\",\"coordinate_system\":\"local_metric_m\""
        << ",\"boundary_type\":\"equal_area_square_placeholder\""
        << ",\"world_width_m\":" << WORLD_WIDTH_M << ",\"world_height_m\":" << WORLD_HEIGHT_M
        << ",\"road_nodes\":" << w.roadNodes.size() << ",\"road_segments\":" << w.roads.size()
        << ",\"road_spatial_cells\":" << w.roadGrid.cells.size()
        << ",\"road_site_attach_projection_tests\":" << w.roadAttachProjectionTests
        << ",\"road_site_attach_full_scans\":" << w.roadAttachFullScans
        << ",\"communities\":" << w.communities.size() << ",\"sites\":" << w.loot.size()
        << ",\"households\":" << w.households.size() << ",\"people\":" << w.sv.size()
        << ",\"zombies\":" << w.zb.size() << "}\n";
    for (const RoadNode& node : w.roadNodes)
        out << "{\"record\":\"road_node\",\"id\":" << node.id
            << ",\"x\":" << node.pos.x << ",\"y\":" << node.pos.y << ",\"z\":" << node.pos.z
            << ",\"degree\":" << node.degree << "}\n";
    for (const Road& road : w.roads) {
        out << "{\"record\":\"road\",\"id\":" << road.id
            << ",\"node_a\":" << road.nodeA << ",\"node_b\":" << road.nodeB
            << ",\"name\":";
        writeJsonString(out, road.name);
        out << ",\"class\":" << static_cast<int>(road.classId)
            << ",\"paved\":" << (road.paved ? "true" : "false")
            << ",\"width_m\":" << road.widthM
            << ",\"speed_limit_kph\":" << static_cast<int>(road.speedLimitKph)
            << ",\"ax\":" << road.a.x << ",\"ay\":" << road.a.y << ",\"az\":" << road.a.z
            << ",\"bx\":" << road.b.x << ",\"by\":" << road.b.y << ",\"bz\":" << road.b.z << "}\n";
    }
    for (const Community& community : w.communities) {
        out << "{\"record\":\"community\",\"name\":";
        writeJsonString(out, community.name);
        out << ",\"x\":" << community.center.x << ",\"y\":" << community.center.y
            << ",\"population\":" << community.population
            << ",\"radius_m\":" << community.radiusM << "}\n";
    }
    for (const Loot& site : w.loot) {
        out << "{\"record\":\"site\",\"id\":" << site.entity.value
            << ",\"pool_index\":" << site.id << ",\"type\":";
        writeJsonString(out, SITE_TYPE_NAME[static_cast<int>(site.type)]);
        out << ",\"name\":";
        writeJsonString(out, site.name);
        out << ",\"x\":" << site.pos.x << ",\"y\":" << site.pos.y << ",\"z\":" << site.pos.z
            << ",\"entrance_x\":" << site.entrancePos.x << ",\"entrance_y\":" << site.entrancePos.y
            << ",\"footprint_width_m\":" << site.footprintWidthM
            << ",\"footprint_depth_m\":" << site.footprintDepthM
            << ",\"rotation_deg\":" << site.rotationDeg
            << ",\"height_m\":" << static_cast<float>(site.floorCount) * FLOOR_HEIGHT_M
            << ",\"floor_count\":" << static_cast<int>(site.floorCount)
            << ",\"bed_count\":" << site.bedCount
            << ",\"road_access_segment_id\":" << site.roadAccessSegmentId
            << ",\"road_access_x\":" << site.roadAccessPos.x
            << ",\"road_access_y\":" << site.roadAccessPos.y
            << ",\"road_access_distance_m\":" << site.roadAccessDistanceM
            << ",\"stock\":" << site.stock << ",\"water_stock\":" << site.waterStock
            << ",\"water_capacity\":" << site.waterCapacity
            << ",\"daily_water_replenishment\":" << site.dailyWaterReplenishment
            << ",\"medical_stock\":" << site.medicalStock
            << ",\"fuel_stock\":" << site.fuelStock
            << ",\"tool_stock\":" << site.toolStock
            << ",\"weapon_stock\":" << site.weaponStock
            << ",\"ammunition_stock\":" << site.ammunitionStock
            << ",\"building_material_stock\":" << site.buildingMaterialStock
            << ",\"seed_stock\":" << site.seedStock << ",\"feed_stock\":" << site.feedStock
            << ",\"livestock\":" << site.livestock
            << ",\"daily_food_production\":" << site.dailyFoodProduction
            << ",\"capacity\":" << site.capacity << ",\"employees\":" << site.employees
            << ",\"household_id\":" << site.householdId << "}\n";
    }
    for (const Household& household : w.households) {
        out << "{\"record\":\"household\",\"id\":" << household.id
            << ",\"site\":" << siteEntityId(w, household.siteId)
            << ",\"prepper\":" << (household.prepper ? "true" : "false")
            << ",\"members\":[";
        for (std::size_t i = 0; i < household.members.size(); ++i) {
            if (i) out << ',';
            const int member = household.members[i];
            out << (member >= 0 && member < static_cast<int>(w.sv.size())
                ? w.sv[member].entity.value : 0);
        }
        out << "]}\n";
    }
    for (const Survivor& person : w.sv) {
        out << "{\"record\":\"survivor\",\"id\":" << person.entity.value
            << ",\"pool_index\":" << person.id << ",\"x\":" << person.pos.x
            << ",\"y\":" << person.pos.y << ",\"z\":" << person.pos.z
            << ",\"road_segment_hint\":" << person.roadSegmentHint
            << ",\"alive\":" << (person.alive ? "true" : "false")
            << ",\"age\":" << static_cast<int>(person.age) << ",\"life_status\":";
        writeJsonString(out, lifeStatusName(person.lifeStatus));
        out << ",\"occupation\":";
        writeJsonString(out, OCCUPATION_NAME[static_cast<int>(person.occupation)]);
        out << ",\"household_id\":" << person.householdId
            << ",\"home_site\":" << siteEntityId(w, person.homeSite)
            << ",\"work_site\":" << siteEntityId(w, person.workSite)
            << ",\"building\":" << siteEntityId(w, person.buildingSite)
            << ",\"floor\":" << static_cast<int>(person.floor)
            << ",\"infection\":";
        writeJsonString(out, infectionStateName(person.infection));
        out << ",\"index_case\":" << (person.indexCase ? "true" : "false")
            << ",\"crisis_state\":";
        writeJsonString(out, CRISIS_STATE_NAME[static_cast<int>(person.crisisState)]);
        out << "}\n";
    }
    for (const Zombie& zombie : w.zb)
        out << "{\"record\":\"zombie\",\"id\":" << zombie.entity.value
            << ",\"pool_index\":" << zombie.id << ",\"x\":" << zombie.pos.x
            << ",\"y\":" << zombie.pos.y << ",\"z\":" << zombie.pos.z
            << ",\"alive\":" << (zombie.alive ? "true" : "false")
            << ",\"type\":\"" << ZTYPE_NAME[static_cast<int>(zombie.type)] << "\"}\n";
    return static_cast<bool>(out);
}

static void writeTimelineHeader(std::ostream& out, const World& w) {
    out << std::setprecision(7)
        << "{\"record\":\"header\",\"schema\":1,\"seed\":" << w.seed
        << ",\"world_width_m\":" << WORLD_WIDTH_M
        << ",\"world_height_m\":" << WORLD_HEIGHT_M
        << ",\"survivors\":" << w.sv.size()
        << ",\"sites\":" << w.loot.size() << "}\n";
}

// Compact time-series frame for the live viewer. Static/rarely changing data
// (skills, traits, household ties, site names) stays in the full snapshot;
// these numeric tuples carry positions and changing state at sampled times.
static void writeTimelineFrame(std::ostream& out, const World& w, const Result& r) {
    std::array<std::uint64_t, N_ACTIONS> survivorActions{};
    std::array<std::uint64_t, N_ZACTIONS> zombieActions{};
    std::array<std::uint64_t, 4> crisisCounts{};
    std::uint64_t alive = 0, livingInfected = 0, symptomatic = 0;
    std::uint64_t foodCarried = 0, waterCarried = 0, edgeCount = 0;
    for (const Survivor& s : w.sv) {
        if (!s.alive) continue;
        ++alive;
        ++survivorActions[static_cast<std::size_t>(s.cur)];
        ++crisisCounts[static_cast<std::size_t>(s.crisisState)];
        livingInfected += s.infection != Survivor::InfectionState::None;
        symptomatic += s.infection == Survivor::InfectionState::Symptomatic;
        foodCarried += static_cast<std::uint64_t>(std::max(0, s.food));
        waterCarried += static_cast<std::uint64_t>(std::max(0, s.water));
        edgeCount += s.bonds.size();
    }
    std::uint64_t livingZombies = 0;
    for (const Zombie& z : w.zb) {
        if (!z.alive) continue;
        ++livingZombies;
        ++zombieActions[static_cast<std::size_t>(z.cur)];
    }
    const std::uint64_t totalFood = r.foodAtSites + r.carriedByAlive + r.carriedByDead;
    const std::uint64_t totalWater = r.waterAtSites + r.waterCarriedByAlive + r.waterCarriedByDead;

    out << std::setprecision(7)
        << "{\"record\":\"frame\",\"sim_seconds\":" << w.simSeconds
        << ",\"survivors\":[";
    bool first = true;
    for (const Survivor& s : w.sv) {
        if (!first) out << ',';
        first = false;
        out << '[' << s.entity.value << ',' << s.pos.x << ',' << s.pos.y << ',' << s.pos.z
            << ',' << (s.alive ? 1 : 0) << ',' << static_cast<int>(s.lifeStatus)
            << ',' << static_cast<int>(s.occupation) << ',' << s.householdId
            << ',' << static_cast<int>(s.cur) << ',' << static_cast<int>(s.crisisState)
            << ',' << static_cast<int>(s.infection) << ',' << s.hp
            << ',' << s.n.hunger << ',' << s.n.thirst << ',' << s.n.fatigue
            << ',' << s.n.stress << ',' << s.n.morale
            << ',' << s.nutritionReserveDays << ',' << s.hydrationReserveDays
            << ',' << s.food << ',' << s.water << ',' << static_cast<int>(s.weapon)
            << ',' << s.ammunition << ',' << s.medicalItems << ',' << s.toolItems
            << ',' << s.seedItems << ',' << s.feedItems
            << ',' << siteEntityId(w, s.buildingSite) << ',' << static_cast<int>(s.floor)
            << ',' << s.outbreakAwareness << ',' << static_cast<unsigned>(s.outbreakKnowledge)
            << ',' << static_cast<unsigned>(s.outbreakRumors)
            << ',' << s.infectionSecondsRemaining << ',' << (s.indexCase ? 1 : 0)
            << ',' << (s.crisisEvacuating ? 1 : 0) << ',' << s.outbreakEvidence
            << ',' << static_cast<unsigned>(s.outbreakEvidenceCount)
            << ',' << s.nextUpdateSeconds << ',' << s.lastOutbreakEvidenceSeconds << ']';
    }
    out << "],\"zombies\":[";
    first = true;
    for (const Zombie& z : w.zb) {
        if (!first) out << ',';
        first = false;
        out << '[' << z.entity.value << ',' << z.pos.x << ',' << z.pos.y << ',' << z.pos.z
            << ',' << (z.alive ? 1 : 0) << ',' << static_cast<int>(z.type)
            << ',' << static_cast<int>(z.cur) << ',' << z.hp << ',' << z.frenzy
            << ',' << siteEntityId(w, z.buildingSite) << ',' << static_cast<int>(z.floor)
            << ',' << z.target.x << ',' << z.target.y << ',' << (z.hasTarget ? 1 : 0)
            << ',' << z.t.speed << ',' << z.t.sight << ',' << z.t.hearing
            << ',' << z.t.aggression << ',' << z.t.persistence << ',' << z.t.herd << ']';
    }
    out << "],\"sites\":[";
    first = true;
    for (const Loot& s : w.loot) {
        if (!first) out << ',';
        first = false;
        out << '[' << s.entity.value << ',' << s.stock << ',' << s.waterStock
            << ',' << s.seedStock << ',' << s.feedStock << ',' << s.medicalStock
            << ',' << s.fuelStock << ',' << s.toolStock << ',' << s.weaponStock
            << ',' << s.ammunitionStock << ',' << s.buildingMaterialStock
            << ',' << s.livestock << ',' << s.employees << ',' << s.staffedWorkSeconds << ']';
    }
    out << "],\"metrics\":{\"sim_seconds\":" << w.simSeconds
        << ",\"alive\":" << alive << ",\"dead\":" << (w.sv.size() - alive)
        << ",\"zombies\":" << livingZombies << ",\"infected\":" << livingInfected
        << ",\"symptomatic\":" << symptomatic
        << ",\"pending_reanimations\":" << w.turning.size()
        << ",\"bites\":" << r.bites << ",\"infections\":" << r.infections
        << ",\"reanimations\":" << r.reanimations << ",\"kills\":" << w.kills
        << ",\"deaths_starvation\":" << r.deaths[static_cast<int>(Survivor::DeathCause::Starvation)]
        << ",\"deaths_dehydration\":" << r.deaths[static_cast<int>(Survivor::DeathCause::Dehydration)]
        << ",\"deaths_zombie\":" << r.deaths[static_cast<int>(Survivor::DeathCause::Zombie)]
        << ",\"deaths_infection\":" << r.deaths[static_cast<int>(Survivor::DeathCause::Infection)]
        << ",\"mean_hunger\":" << r.meanHunger << ",\"mean_thirst\":" << r.meanThirst
        << ",\"mean_reserve_days\":" << r.meanReserveDays
        << ",\"mean_hydration_days\":" << r.meanHydrationReserveDays
        << ",\"mean_hp\":" << r.meanHp << ",\"food_remaining\":" << totalFood
        << ",\"food_eaten\":" << r.foodEaten << ",\"food_collected\":" << r.foodCollected
        << ",\"food_produced\":" << r.foodProduced << ",\"water_remaining\":" << totalWater
        << ",\"water_drunk\":" << r.waterDrunk << ",\"water_produced\":" << r.waterProduced
        << ",\"resource_conflicts\":" << r.resourceConflicts
        << ",\"survivor_ai_updates\":" << w.survivorThinkEvents
        << ",\"zombie_ai_updates\":" << w.zombieThinkEvents
        << ",\"road_route_calls\":" << w.roadRouteCalls
        << ",\"road_route_fallbacks\":" << w.roadRouteFallbacks
        << ",\"road_travel_projection_tests\":" << w.roadTravelProjectionTests
        << ",\"road_travel_full_scans\":" << w.roadTravelFullScans
        << ",\"road_travel_distance_m\":" << w.roadTravelDistanceM
        << ",\"road_access_distance_m\":" << w.roadAccessDistanceM
        << ",\"relationships\":" << edgeCount
        << ",\"events\":" << w.totalEventsRecorded
        << ",\"routine\":" << crisisCounts[static_cast<int>(CrisisState::Routine)]
        << ",\"concerned\":" << crisisCounts[static_cast<int>(CrisisState::Concerned)]
        << ",\"alerted\":" << crisisCounts[static_cast<int>(CrisisState::Alerted)]
        << ",\"survival\":" << crisisCounts[static_cast<int>(CrisisState::Survival)]
        << ",\"survivor_actions\":[";
    for (std::size_t i = 0; i < survivorActions.size(); ++i) {
        if (i) out << ',';
        out << survivorActions[i];
    }
    out << "],\"zombie_actions\":[";
    for (std::size_t i = 0; i < zombieActions.size(); ++i) {
        if (i) out << ',';
        out << zombieActions[i];
    }
    out << "]}}\n";
}

static void printActionMetrics(const World& w) {
    std::array<std::uint64_t, N_ACTIONS> active{};
    for (const Survivor& s : w.sv)
        if (s.alive) ++active[static_cast<std::size_t>(s.cur)];
    std::printf("ACTIONS active:");
    for (int a = 0; a < N_ACTIONS; ++a)
        std::printf(" %s=%llu", ACTION_NAME[a], static_cast<unsigned long long>(active[a]));
    std::printf(" | update events:");
    for (int a = 0; a < N_ACTIONS; ++a)
        std::printf(" %s=%llu", ACTION_NAME[a], static_cast<unsigned long long>(w.survivorUpdatesByAction[a]));
    std::printf("\nACTION outcomes (progress/no-target/no-resource/no-effect):");
    for (int a = 0; a < N_ACTIONS; ++a) {
        const ActionCounters& c = w.survivorActionOutcomes[a];
        std::printf(" %s=%llu/%llu/%llu/%llu", ACTION_NAME[a],
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::Progress)]),
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoTarget)]),
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoResource)]),
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoEffect)]));
    }
    std::uint64_t totalWorkSeconds = 0;
    for (std::uint64_t seconds : w.workSecondsByOccupation) totalWorkSeconds += seconds;
    std::uint64_t farmSiteWorkSeconds = 0;
    for (const Loot& site : w.loot)
        if (site.type == SiteType::Farm || site.type == SiteType::PoultryFarm)
            farmSiteWorkSeconds += static_cast<std::uint64_t>(std::max(0.0, site.staffedWorkSeconds));
    std::printf("\nWORK      active hours %.1f | study hours %.1f | staffed farm-site hours %.1f | farm meals %llu | seed/feed units used %llu/%llu | workplace treatments %llu\n",
                totalWorkSeconds / 3600.0, w.studySeconds / 3600.0, farmSiteWorkSeconds / 3600.0,
                static_cast<unsigned long long>(w.farmFoodProduced),
                static_cast<unsigned long long>(w.farmSeedUnitsConsumed),
                static_cast<unsigned long long>(w.farmFeedUnitsConsumed),
                static_cast<unsigned long long>(w.workplaceMedicalTreatments));
    std::printf("          work hours by occupation:");
    for (std::size_t i = 0; i < w.workSecondsByOccupation.size(); ++i) {
        if (w.workSecondsByOccupation[i] == 0) continue;
        std::printf(" %s=%.1f", OCCUPATION_NAME[i], w.workSecondsByOccupation[i] / 3600.0);
    }
    std::printf("\n");
    std::uint64_t workersOnShift = 0, workersNearSite = 0;
    std::uint64_t workersWorkingNow = 0, workersCommutingNow = 0;
    std::uint64_t assignedWorkers = 0, longCommutes = 0;
    double totalCommuteDistanceM = 0.0;
    float maxCommuteDistanceM = 0.f;
    const unsigned currentHour = w.hourOfDay();
    for (const Survivor& s : w.sv) {
        if (!s.alive || s.homeSite < 0 || s.homeSite >= static_cast<int>(w.loot.size()) ||
            s.workSite < 0 || s.workSite >= static_cast<int>(w.loot.size()) ||
            (s.lifeStatus != LifeStatus::Employed && s.lifeStatus != LifeStatus::Student)) continue;
        const float distanceM = std::sqrt(dist2XY(w.loot[s.homeSite].pos, w.loot[s.workSite].pos));
        ++assignedWorkers;
        totalCommuteDistanceM += distanceM;
        maxCommuteDistanceM = std::max(maxCommuteDistanceM, distanceM);
        if (distanceM > 5000.f) ++longCommutes;
        const bool onShift = s.nightShift
            ? (currentHour >= s.shiftStartHour || currentHour < s.shiftEndHour)
            : (currentHour >= s.shiftStartHour && currentHour < s.shiftEndHour);
        if (!onShift) continue;
        ++workersOnShift;
        if (dist2XY(s.pos, w.loot[s.workSite].pos) <= 100.f) ++workersNearSite;
        if (s.cur == Action::Work) ++workersWorkingNow;
        if (s.cur == Action::Commute) ++workersCommutingNow;
    }
    std::printf("          attendance now on-shift/within-10m/working/commuting %llu/%llu/%llu/%llu | home-work distance avg/max %.0f/%.0fm, >5km %llu/%llu\n",
                static_cast<unsigned long long>(workersOnShift),
                static_cast<unsigned long long>(workersNearSite),
                static_cast<unsigned long long>(workersWorkingNow),
                static_cast<unsigned long long>(workersCommutingNow),
                assignedWorkers ? totalCommuteDistanceM / assignedWorkers : 0.0,
                maxCommuteDistanceM,
                static_cast<unsigned long long>(longCommutes),
                static_cast<unsigned long long>(assignedWorkers));
    std::printf("ROAD TRAVEL route updates=%llu | road distance %.1f km | site-access distance %.1f km | route fallbacks %llu\n",
                static_cast<unsigned long long>(w.roadRouteCalls),
                w.roadTravelDistanceM / 1000.0, w.roadAccessDistanceM / 1000.0,
                static_cast<unsigned long long>(w.roadRouteFallbacks));
    std::printf("ROAD INDEX cells=%zu | site-attach projections=%llu (full scans %llu) | travel projections=%llu (full scans %llu)\n",
                w.roadGrid.cells.size(),
                static_cast<unsigned long long>(w.roadAttachProjectionTests),
                static_cast<unsigned long long>(w.roadAttachFullScans),
                static_cast<unsigned long long>(w.roadTravelProjectionTests),
                static_cast<unsigned long long>(w.roadTravelFullScans));
    std::array<std::uint64_t, N_ZACTIONS> activeZombies{};
    for (const Zombie& z : w.zb)
        if (z.alive) ++activeZombies[static_cast<std::size_t>(z.cur)];
    std::printf("\nZOMBIE ACTIONS active:");
    for (int a = 0; a < N_ZACTIONS; ++a)
        std::printf(" %s=%llu", ZACTION_NAME[a], static_cast<unsigned long long>(activeZombies[a]));
    std::printf(" | update events:");
    for (int a = 0; a < N_ZACTIONS; ++a)
        std::printf(" %s=%llu", ZACTION_NAME[a], static_cast<unsigned long long>(w.zombieUpdatesByAction[a]));
    std::printf(" | outcomes (progress/no-target/no-resource/no-effect):");
    for (int a = 0; a < N_ZACTIONS; ++a) {
        const ActionCounters& c = w.zombieActionOutcomes[a];
        std::printf(" %s=%llu/%llu/%llu/%llu", ZACTION_NAME[a],
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::Progress)]),
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoTarget)]),
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoResource)]),
                    static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoEffect)]));
    }
    std::printf("\nNOISE total-emitted=%llu live=%zu peak-live=%llu grid-builds=%llu\n",
                static_cast<unsigned long long>(w.noisesEmitted), w.activeNoiseIndices.size(),
                static_cast<unsigned long long>(w.peakLiveNoises),
                static_cast<unsigned long long>(w.noiseGridBuilds));
}

// Scenario options set from the command line and applied when the county is built.
static std::uint64_t g_outbreakDelaySeconds = 0;
static bool g_supplyEnabled = true;

static void printSupplyStatus(const World& w) {
    const SupplyChain& sc = w.supply;
    if (!sc.enabled) return;
    const Loot* works = sc.waterWorksSite >= 0 ? &w.loot[sc.waterWorksSite] : nullptr;
    std::printf("SUPPLY    staffing utilities %.0f%% transport %.0f%% retail %.0f%% | grid power %.0f%% | reservoir %d/%d L\n",
                100.f * sc.utilityStaffing, 100.f * sc.transportStaffing, 100.f * sc.retailStaffing,
                100.f * sc.gridPower, works ? works->waterStock : 0, sc.reservoirCapacity);
    std::printf("          water: treated %llu L | tap delivered %llu L | private wells drew %llu L\n",
                static_cast<unsigned long long>(sc.waterTreated),
                static_cast<unsigned long long>(sc.tapWaterDelivered),
                static_cast<unsigned long long>(sc.wellWaterDrawn));
    std::printf("          food: imported %llu | farm shipments %llu | store deliveries %llu | household shopping %llu meals in %llu trips (blocked: no shopper %llu, no stock/closed %llu)\n",
                static_cast<unsigned long long>(sc.foodImported),
                static_cast<unsigned long long>(sc.foodFarmShipped),
                static_cast<unsigned long long>(sc.foodStoreDelivered),
                static_cast<unsigned long long>(sc.foodShopped),
                static_cast<unsigned long long>(sc.shoppingTrips),
                static_cast<unsigned long long>(sc.shoppingBlockedNoShopper),
                static_cast<unsigned long long>(sc.shoppingBlockedNoStock));
    if (w.outbreakPending)
        std::printf("          outbreak pending: index cases seed at day %llu\n",
                    static_cast<unsigned long long>(w.outbreakStartSeconds / SECONDS_PER_DAY + 1));
}

static void printSnapshot(const World& w, const Result& r, std::uint64_t initialFood,
                          std::uint64_t initialWater,
                          std::uint64_t initialSeeds, std::uint64_t initialFeed,
                          std::uint64_t initialZombies, double realSeconds,
                          std::uint64_t simulatedElapsedSeconds, double intervalRealSeconds,
                          std::uint64_t intervalSimulatedSeconds,
                          std::uint64_t intervalSurvivorEvents,
                          std::uint64_t intervalZombieEvents, bool final = false) {
    const std::int64_t foodNow = static_cast<std::int64_t>(r.foodAtSites) + r.carriedByAlive + r.carriedByDead;
    const std::int64_t foodExpected = static_cast<std::int64_t>(initialFood + r.foodProduced) -
                                      static_cast<std::int64_t>(r.foodEaten);
    const std::int64_t foodDelta = foodNow - foodExpected;
    const std::uint64_t waterNow = r.waterAtSites + r.waterCarriedByAlive + r.waterCarriedByDead;
    const std::uint64_t waterSupplied = initialWater + r.waterProduced;
    const std::uint64_t waterExpected = waterSupplied >= r.waterDrunk
        ? waterSupplied - r.waterDrunk : 0;
    const std::int64_t waterDelta = static_cast<std::int64_t>(waterNow) -
                                    static_cast<std::int64_t>(waterExpected);
    const double seedsExpected = static_cast<double>(initialSeeds) -
        r.farmSeedUnitsConsumed - r.seedUseRemainderAtSites;
    const double feedExpected = static_cast<double>(initialFeed) -
        r.farmFeedUnitsConsumed - r.feedUseRemainderAtSites;
    const double seedsNow = static_cast<double>(r.seedAtSites + r.seedCarryByAlive + r.seedCarryByDead) -
                            r.seedUseRemainderAtSites;
    const double feedNow = static_cast<double>(r.feedAtSites + r.feedCarryByAlive + r.feedCarryByDead) -
                           r.feedUseRemainderAtSites;
    const double seedsBalanceDelta = seedsNow - seedsExpected;
    const double feedBalanceDelta = feedNow - feedExpected;
    const std::int64_t infectionDelta = static_cast<std::int64_t>(r.infections) - r.infected -
                                        r.pendingReanimations - static_cast<std::int64_t>(r.reanimations);
    const std::uint64_t risenZombies = w.zb.size() >= initialZombies ? w.zb.size() - initialZombies : 0;
    const std::uint64_t deadZombies = w.zb.size() >= static_cast<size_t>(r.zombies)
        ? w.zb.size() - static_cast<size_t>(r.zombies) : 0;
    const std::uint64_t deaths = w.sv.size() - static_cast<size_t>(r.alive);
    const std::size_t survivorsInside = static_cast<std::size_t>(std::count_if(
        w.sv.begin(), w.sv.end(), [](const Survivor& s) { return s.alive && s.buildingSite >= 0; }));
    const std::size_t zombiesInside = static_cast<std::size_t>(std::count_if(
        w.zb.begin(), w.zb.end(), [](const Zombie& z) { return z.alive && z.buildingSite >= 0; }));
    struct SpreadCell { int alive = 0, infectedEver = 0, zombies = 0; };
    std::array<SpreadCell, 64> spread{};
    auto cellIndex = [](Vec pos) {
        const int x = std::clamp(static_cast<int>(pos.x / WORLD_WIDTH_M * 8.f), 0, 7);
        const int y = std::clamp(static_cast<int>(pos.y / WORLD_HEIGHT_M * 8.f), 0, 7);
        return y * 8 + x;
    };
    for (const Survivor& s : w.sv) {
        if (s.alive) ++spread[static_cast<std::size_t>(cellIndex(s.pos))].alive;
        if (s.infection != Survivor::InfectionState::None)
            ++spread[static_cast<std::size_t>(cellIndex(s.infectionOriginPos))].infectedEver;
    }
    for (const Zombie& z : w.zb)
        if (z.alive) ++spread[static_cast<std::size_t>(cellIndex(z.pos))].zombies;
    std::array<int, 4> topCells{-1, -1, -1, -1};
    int affectedSpreadCells = 0;
    for (int cell = 0; cell < static_cast<int>(spread.size()); ++cell) {
        const int score = spread[static_cast<std::size_t>(cell)].infectedEver +
                          spread[static_cast<std::size_t>(cell)].zombies;
        if (score == 0) continue;
        ++affectedSpreadCells;
        for (std::size_t rank = 0; rank < topCells.size(); ++rank) {
            const int current = topCells[rank];
            const int currentScore = current < 0 ? -1 :
                spread[static_cast<std::size_t>(current)].infectedEver +
                spread[static_cast<std::size_t>(current)].zombies;
            if (score > currentScore) {
                for (std::size_t shift = topCells.size() - 1; shift > rank; --shift)
                    topCells[shift] = topCells[shift - 1];
                topCells[rank] = cell;
                break;
            }
        }
    }
    const std::uint64_t initialCases = static_cast<std::uint64_t>(w.initialInfectionCount);
    const std::uint64_t infectionsByBite = r.infections > initialCases
        ? r.infections - initialCases : 0;
    std::printf("\n[%s DAY %llu %02u:%02u | total wall %.2fs | total sim %llu sec | last interval %.2fs, %llu sim-sec (%.0f sim-sec/wall-sec)]\n",
                final ? "FINAL" : "SIM",
                static_cast<unsigned long long>(w.dayNumber() + 1), w.hourOfDay(), w.minuteOfHour(),
                realSeconds, static_cast<unsigned long long>(simulatedElapsedSeconds), intervalRealSeconds,
                static_cast<unsigned long long>(intervalSimulatedSeconds),
                intervalRealSeconds > 0.0 ? intervalSimulatedSeconds / intervalRealSeconds : 0.0);
    std::printf("PEOPLE    alive %d / %zu | deaths %llu (infection %llu, zombie %llu, starvation %llu, dehydration %llu, other %llu)\n",
                r.alive, w.sv.size(), static_cast<unsigned long long>(deaths),
                static_cast<unsigned long long>(r.deaths[static_cast<int>(Survivor::DeathCause::Infection)]),
                static_cast<unsigned long long>(r.deaths[static_cast<int>(Survivor::DeathCause::Zombie)]),
                static_cast<unsigned long long>(r.deaths[static_cast<int>(Survivor::DeathCause::Starvation)]),
                static_cast<unsigned long long>(r.deaths[static_cast<int>(Survivor::DeathCause::Dehydration)]),
                static_cast<unsigned long long>(r.deaths[static_cast<int>(Survivor::DeathCause::Other)]));
    std::printf("BUILDINGS survivors inside %zu | zombies inside %zu | entries/exits %llu/%llu | stair-floor changes %llu\n",
                survivorsInside, zombiesInside,
                static_cast<unsigned long long>(w.buildingEntries),
                static_cast<unsigned long long>(w.buildingExits),
                static_cast<unsigned long long>(w.stairFloorChanges));
    std::printf("SPREAD    top 5 km cells [x,y alive/ever-infected/zombies]:");
    for (int cellId : topCells) {
        if (cellId < 0) continue;
        const SpreadCell& cell = spread[static_cast<std::size_t>(cellId)];
        std::printf(" (%d,%d %d/%d/%d)", cellId % 8, cellId / 8,
                    cell.alive, cell.infectedEver, cell.zombies);
    }
    std::printf("\n");
    const Loot* hospital = nullptr;
    for (const Loot& site : w.loot) {
        if (site.type == SiteType::Hospital) { hospital = &site; break; }
    }
    if (hospital) {
        constexpr float bandsM[] = {5000.f, 10000.f, 20000.f};
        std::uint64_t infectedEver[4] = {}, activeZombiesByRange[4] = {};
        float farthestActiveZombieM = 0.f;
        for (const Survivor& s : w.sv) {
            if (s.infection == Survivor::InfectionState::None) continue;
            const float distance = std::sqrt(dist2XY(s.infectionOriginPos, hospital->pos));
            std::size_t band = 0;
            while (band < 3 && distance > bandsM[band]) ++band;
            ++infectedEver[band];
        }
        for (const Zombie& z : w.zb) {
            if (!z.alive) continue;
            const float distance = std::sqrt(dist2XY(z.pos, hospital->pos));
            farthestActiveZombieM = std::max(farthestActiveZombieM, distance);
            std::size_t band = 0;
            while (band < 3 && distance > bandsM[band]) ++band;
            ++activeZombiesByRange[band];
        }
        std::printf("REACH     infection origins by hospital range <5/<10/<20/>20 km: %llu/%llu/%llu/%llu | active zombies: %llu/%llu/%llu/%llu | affected 5km cells %d/64 | farthest active zombie %.1f km\n",
                    static_cast<unsigned long long>(infectedEver[0]),
                    static_cast<unsigned long long>(infectedEver[1]),
                    static_cast<unsigned long long>(infectedEver[2]),
                    static_cast<unsigned long long>(infectedEver[3]),
                    static_cast<unsigned long long>(activeZombiesByRange[0]),
                    static_cast<unsigned long long>(activeZombiesByRange[1]),
                    static_cast<unsigned long long>(activeZombiesByRange[2]),
                    static_cast<unsigned long long>(activeZombiesByRange[3]),
                    affectedSpreadCells, farthestActiveZombieM / 1000.f);
    }
    std::printf("OUTBREAK  infected alive %d (%d symptomatic) | bite attempts %llu | infections total %llu (initial cases %llu; by bites %llu)\n",
                r.infected, r.symptomatic, static_cast<unsigned long long>(r.bites),
                static_cast<unsigned long long>(r.infections), static_cast<unsigned long long>(initialCases),
                static_cast<unsigned long long>(infectionsByBite));
    std::array<std::uint64_t, 4> crisisCounts{};
    std::array<std::uint64_t, N_CRISIS_EVIDENCE> crisisEvidenceCounts{};
    std::array<std::uint64_t, N_OUTBREAK_FACTS> knownOutbreakFacts{};
    std::array<std::uint64_t, N_OUTBREAK_FACTS> rumoredOutbreakFacts{};
    std::uint64_t crisisEvacuees = 0;
    double totalAwareness = 0.0;
    double unconfirmedRumorConfidenceTotal = 0.0;
    std::uint64_t rumorConfidenceSamples = 0;
    for (const Survivor& survivor : w.sv) {
        if (!survivor.alive) continue;
        ++crisisCounts[static_cast<std::size_t>(survivor.crisisState)];
        for (std::size_t bit = 0; bit < crisisEvidenceCounts.size(); ++bit)
            if (survivor.outbreakEvidence & CRISIS_EVIDENCE_BITS[bit])
                ++crisisEvidenceCounts[bit];
        for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact) {
            if (survivor.outbreakKnowledge & OUTBREAK_FACT_BITS[fact]) ++knownOutbreakFacts[fact];
            if (survivor.outbreakRumors & OUTBREAK_FACT_BITS[fact]) {
                ++rumoredOutbreakFacts[fact];
                if (!(survivor.outbreakKnowledge & OUTBREAK_FACT_BITS[fact])) {
                    unconfirmedRumorConfidenceTotal += survivor.outbreakFactConfidence[fact];
                    ++rumorConfidenceSamples;
                }
            }
        }
        crisisEvacuees += survivor.crisisEvacuating ? 1u : 0u;
        totalAwareness += survivor.outbreakAwareness;
    }
    std::printf("CRISIS    awareness avg %.3f | routine/concerned/alerted/survival %llu/%llu/%llu/%llu | evacuating now %llu | evacuation starts/completions/abandoned %llu/%llu/%llu | rumor transfers %llu | state changes %llu\n",
                r.alive ? totalAwareness / r.alive : 0.0,
                static_cast<unsigned long long>(crisisCounts[0]),
                static_cast<unsigned long long>(crisisCounts[1]),
                static_cast<unsigned long long>(crisisCounts[2]),
                static_cast<unsigned long long>(crisisCounts[3]),
                static_cast<unsigned long long>(crisisEvacuees),
                static_cast<unsigned long long>(w.crisisEvacuationsStarted),
                static_cast<unsigned long long>(w.crisisEvacuationsCompleted),
                static_cast<unsigned long long>(w.crisisEvacuationsAbandoned),
                static_cast<unsigned long long>(w.crisisRumorTransmissions),
                static_cast<unsigned long long>(w.crisisStateTransitions));
    std::printf("          evidence among living seen-zombie/heard/symptom/bite/bitten/death/rumor/self-symptom/reanimation %llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu | evidence events %llu\n",
                static_cast<unsigned long long>(crisisEvidenceCounts[0]),
                static_cast<unsigned long long>(crisisEvidenceCounts[1]),
                static_cast<unsigned long long>(crisisEvidenceCounts[2]),
                static_cast<unsigned long long>(crisisEvidenceCounts[3]),
                static_cast<unsigned long long>(crisisEvidenceCounts[4]),
                static_cast<unsigned long long>(crisisEvidenceCounts[5]),
                static_cast<unsigned long long>(crisisEvidenceCounts[6]),
                static_cast<unsigned long long>(crisisEvidenceCounts[7]),
                static_cast<unsigned long long>(crisisEvidenceCounts[8]),
                static_cast<unsigned long long>(w.crisisEvidenceEvents));
    std::printf("LEARNING  direct zombie-threat/bite-transmission/reanimation %llu/%llu/%llu | ever heard as rumor %llu/%llu/%llu (unconfirmed mean confidence %.3f) | learned/rumors/corroborated/confirmed %llu/%llu/%llu/%llu\n",
                static_cast<unsigned long long>(knownOutbreakFacts[0]),
                static_cast<unsigned long long>(knownOutbreakFacts[1]),
                static_cast<unsigned long long>(knownOutbreakFacts[2]),
                static_cast<unsigned long long>(rumoredOutbreakFacts[0]),
                static_cast<unsigned long long>(rumoredOutbreakFacts[1]),
                static_cast<unsigned long long>(rumoredOutbreakFacts[2]),
                rumorConfidenceSamples ? unconfirmedRumorConfidenceTotal / rumorConfidenceSamples : 0.0,
                static_cast<unsigned long long>(w.crisisFactsLearned),
                static_cast<unsigned long long>(w.crisisFactRumors),
                static_cast<unsigned long long>(w.crisisFactCorroborations),
                static_cast<unsigned long long>(w.crisisFactConfirmations));
    std::printf("          bite outcomes: new infections %llu | failed infection rolls %llu | repeat bites on already infected %llu\n",
                static_cast<unsigned long long>(w.biteInfections),
                static_cast<unsigned long long>(w.biteFailedRolls),
                static_cast<unsigned long long>(w.repeatBiteAttempts));
    const long long biteTargetDelta = static_cast<long long>(w.bites) -
        static_cast<long long>(w.combat.zombieBitesOnUninfected + w.combat.zombieBitesOnInfected);
    const long long firstBiteRollDelta = static_cast<long long>(w.combat.zombieBitesOnUninfected) -
        static_cast<long long>(w.biteInfections + w.biteFailedRolls);
    const long long repeatBiteDelta = static_cast<long long>(w.combat.zombieBitesOnInfected) -
        static_cast<long long>(w.repeatBiteAttempts);
    std::printf("          bite ledger deltas total/first-rolls/repeats %lld/%lld/%lld (all zero means balanced)\n",
                biteTargetDelta, firstBiteRollDelta, repeatBiteDelta);
    std::printf("          infected bodies waiting %d | risen %llu | zombies alive %d | zombies killed %ld | zombie records %zu | infection accounting remainder %lld\n",
                r.pendingReanimations, static_cast<unsigned long long>(r.reanimations), r.zombies, w.kills,
                w.zb.size(), static_cast<long long>(infectionDelta));
    const double survivorHitRate = w.combat.survivorMeleeAttempts
        ? 100.0 * static_cast<double>(w.combat.survivorMeleeHits) /
            static_cast<double>(w.combat.survivorMeleeAttempts)
        : 0.0;
    std::printf("COMBAT    survivor melee: moves %llu (stairs %llu) | strike checks %llu | hits %llu (%.1f%%) | misses %llu | zombie damage %.1f | kills %llu | no target/dead %llu/%llu\n",
                static_cast<unsigned long long>(w.combat.survivorFightMoveSteps),
                static_cast<unsigned long long>(w.combat.survivorFightStairSteps),
                static_cast<unsigned long long>(w.combat.survivorMeleeAttempts),
                static_cast<unsigned long long>(w.combat.survivorMeleeHits), survivorHitRate,
                static_cast<unsigned long long>(w.combat.survivorMeleeMisses),
                w.combat.survivorMeleeDamage,
                static_cast<unsigned long long>(w.combat.survivorMeleeKills),
                static_cast<unsigned long long>(w.combat.survivorFightNoTarget),
                static_cast<unsigned long long>(w.combat.survivorFightDeadTarget));
    std::printf("          firearms: shots %llu | hits/misses %llu/%llu | damage %.1f | kills %llu\n",
                static_cast<unsigned long long>(w.combat.survivorShotsFired),
                static_cast<unsigned long long>(w.combat.survivorShotsHit),
                static_cast<unsigned long long>(w.combat.survivorShotsMissed),
                w.combat.survivorFirearmDamage,
                static_cast<unsigned long long>(w.combat.survivorFirearmKills));
    std::printf("          decisions with zombie in view (fight/flee/hide/other): armed %llu/%llu/%llu/%llu | unarmed %llu/%llu/%llu/%llu\n",
                static_cast<unsigned long long>(w.combat.viewDecisions[1][0]), static_cast<unsigned long long>(w.combat.viewDecisions[1][1]),
                static_cast<unsigned long long>(w.combat.viewDecisions[1][2]), static_cast<unsigned long long>(w.combat.viewDecisions[1][3]),
                static_cast<unsigned long long>(w.combat.viewDecisions[0][0]), static_cast<unsigned long long>(w.combat.viewDecisions[0][1]),
                static_cast<unsigned long long>(w.combat.viewDecisions[0][2]), static_cast<unsigned long long>(w.combat.viewDecisions[0][3]));
    {
        const ShelterMetrics& sh = w.shelter;
        std::printf("          shelter: sought %llu | reached %llu | no destination %llu | abandoned %llu | refuge compromised %llu | shelter-in-place starts %llu\n",
                    static_cast<unsigned long long>(sh.sought), static_cast<unsigned long long>(sh.reached),
                    static_cast<unsigned long long>(sh.noDestination), static_cast<unsigned long long>(sh.abandoned),
                    static_cast<unsigned long long>(sh.compromised),
                    static_cast<unsigned long long>(sh.shelterInPlaceStarts));
        std::printf("          barricades: actions %llu (%.0f build-seconds) | raised >=50%% %llu | zombie break-seconds %.0f | breached %llu | opened by occupants %llu\n",
                    static_cast<unsigned long long>(sh.barricadeActions), sh.barricadeBuildSeconds,
                    static_cast<unsigned long long>(sh.barricadesRaised), sh.zombieBreakSeconds,
                    static_cast<unsigned long long>(sh.barricadeBreaches),
                    static_cast<unsigned long long>(sh.barricadesOpenedByOccupants));
        std::printf("          refuge chosen by type (sought/reached):");
        for (int type = 0; type < N_SITE_TYPES; ++type)
            if (sh.soughtByType[type] > 0)
                std::printf(" %s=%llu/%llu", SITE_TYPE_NAME[type],
                            static_cast<unsigned long long>(sh.soughtByType[type]),
                            static_cast<unsigned long long>(sh.reachedByType[type]));
        std::printf("\n");
    }
    std::printf("          zombie melee: connected bites %llu (uninfected/infected targets %llu/%llu) | no prey/dead/out of reach/cooldown/crowd %llu/%llu/%llu/%llu/%llu | retargets after death %llu | human damage %.1f | lethal bites %llu | post-mortem turns %llu\n",
                static_cast<unsigned long long>(w.bites),
                static_cast<unsigned long long>(w.combat.zombieBitesOnUninfected),
                static_cast<unsigned long long>(w.combat.zombieBitesOnInfected),
                static_cast<unsigned long long>(w.combat.zombieAttackNoTarget),
                static_cast<unsigned long long>(w.combat.zombieAttackDeadTarget),
                static_cast<unsigned long long>(w.combat.zombieAttackOutOfReach),
                static_cast<unsigned long long>(w.combat.zombieAttackCooldownBlocked),
                static_cast<unsigned long long>(w.combat.zombieAttackCrowdBlocked),
                static_cast<unsigned long long>(w.combat.zombieAttackRetargets),
                w.combat.zombieBiteDamage,
                static_cast<unsigned long long>(w.combat.zombieLethalBites),
                static_cast<unsigned long long>(w.postMortemTurns));
    std::printf("          same-sim-second pile-ons: victim-seconds with 2+ zombies %llu | extra connected bites %llu | max attackers on one victim %llu | duplicate same-zombie bites/due events %llu/%llu | bite audit mismatches %llu\n",
                static_cast<unsigned long long>(w.combat.zombieVictimTicksWithMultipleAttackers),
                static_cast<unsigned long long>(w.combat.zombieBitesBeyondFirstOnVictimTick),
                static_cast<unsigned long long>(w.combat.zombieMaxAttackersOnVictimTick),
                static_cast<unsigned long long>(w.combat.duplicateZombieBitesOnVictimTick),
                static_cast<unsigned long long>(w.combat.duplicateZombieDueEvents),
                static_cast<unsigned long long>(w.combat.zombieBiteAuditMismatches));
    std::printf("NEEDS     hunger %.3f (>=.70/full %d/%d; food reserve %.1f days, <=%.0f/depleted %d/%d) | thirst %.3f (>=.70/full %d/%d; water reserve %.1f days, <=%.0f/depleted %d/%d) | HP %.3f | fatigue/stress/morale %.2f/%.2f/%.2f\n",
                r.meanHunger, r.hungry, r.maxHunger, r.meanReserveDays, LOW_RESERVE_DAYS,
                r.lowReserve, r.depletedReserve, r.meanThirst, r.thirsty, r.maxThirst,
                r.meanHydrationReserveDays, WATER_RESERVE_MIN_DAYS,
                r.lowWaterReserve, r.depletedWaterReserve,
                r.meanHp, r.meanFatigue, r.meanStress, r.meanMorale);
    std::printf("FOOD      current: sites %llu + alive carry %llu + dead carry %llu = %lld | expected: start %llu + produced %llu - eaten %llu = %lld | balance delta %lld\n",
                static_cast<unsigned long long>(r.foodAtSites),
                static_cast<unsigned long long>(r.carriedByAlive),
                static_cast<unsigned long long>(r.carriedByDead), static_cast<long long>(foodNow),
                static_cast<unsigned long long>(initialFood), static_cast<unsigned long long>(r.foodProduced),
                static_cast<unsigned long long>(r.foodEaten), static_cast<long long>(foodExpected),
                static_cast<long long>(foodDelta));
    std::printf("          scavenged %llu (transfer, not new food) | resource disputes %llu | initial zombies %llu | zombies risen this run %llu | zombie records dead %llu\n",
                static_cast<unsigned long long>(r.foodCollected),
                static_cast<unsigned long long>(r.resourceConflicts),
                static_cast<unsigned long long>(initialZombies),
                static_cast<unsigned long long>(risenZombies), static_cast<unsigned long long>(deadZombies));
    std::printf("          meals by source: carried %llu | home pantry %llu | public sites %llu | shared between people %llu\n",
                static_cast<unsigned long long>(w.foodEatenFromCarry),
                static_cast<unsigned long long>(w.foodEatenAtHome),
                static_cast<unsigned long long>(w.foodEatenAtPublicSite),
                static_cast<unsigned long long>(w.foodShared));
    std::printf("          on-site stocks: household %llu | public retail/service %llu | farms/food processing %llu\n",
                static_cast<unsigned long long>(r.foodAtHomes),
                static_cast<unsigned long long>(r.foodAtPublicSites),
                static_cast<unsigned long long>(r.foodAtProducers));
    std::printf("WATER     current: sites %llu + alive carry %llu + dead carry %llu = %llu | expected: start %llu + produced %llu - drunk %llu = %llu | balance delta %lld\n",
                static_cast<unsigned long long>(r.waterAtSites),
                static_cast<unsigned long long>(r.waterCarriedByAlive),
                static_cast<unsigned long long>(r.waterCarriedByDead),
                static_cast<unsigned long long>(waterNow),
                static_cast<unsigned long long>(initialWater),
                static_cast<unsigned long long>(r.waterProduced),
                static_cast<unsigned long long>(r.waterDrunk),
                static_cast<unsigned long long>(waterExpected),
                static_cast<long long>(waterDelta));
    std::printf("          water transfers collected %llu (sites to people) | drank %llu liters: carried/home/public %llu/%llu/%llu\n",
                static_cast<unsigned long long>(r.waterCollected),
                static_cast<unsigned long long>(r.waterDrunk),
                static_cast<unsigned long long>(r.waterDrunkFromCarry),
                static_cast<unsigned long long>(r.waterDrunkAtHome),
                static_cast<unsigned long long>(r.waterDrunkAtSite));
    std::printf("          on-site stocks: household %llu | springs/wells %llu | utility %llu | other public sites %llu\n",
                static_cast<unsigned long long>(r.waterAtHomes),
                static_cast<unsigned long long>(r.waterAtWells),
                static_cast<unsigned long long>(r.waterAtUtilities),
                static_cast<unsigned long long>(r.waterAtOtherSites));
    printSupplyStatus(w);
    if (final) {
        struct WaterAccess {
            std::uint64_t people = 0, carrying = 0, homeStock = 0, currentBuilding = 0;
            std::uint64_t knownWaterLocations = 0, maxKnownWaterLocations = 0;
            std::uint64_t knownUnder1Km = 0, knownUnder5Km = 0, knownUnder15Km = 0;
            std::uint64_t knownFarther = 0, noKnownStock = 0;
            double nearestDistanceM = 0.0;
        } allLiving, depleted;
        auto addAccess = [&](WaterAccess& access, const Survivor& survivor) {
            ++access.people;
            access.carrying += survivor.water > 0;
            const bool homeStock = survivor.homeSite >= 0 &&
                survivor.homeSite < static_cast<int>(w.loot.size()) &&
                w.loot[survivor.homeSite].waterStock > 0;
            access.homeStock += homeStock;
            access.currentBuilding += survivor.buildingSite >= 0 &&
                survivor.buildingSite < static_cast<int>(w.loot.size()) &&
                w.loot[survivor.buildingSite].waterStock > 0;
            access.knownWaterLocations += survivor.knownWaterSites.size();
            access.maxKnownWaterLocations = std::max<std::uint64_t>(
                access.maxKnownWaterLocations, survivor.knownWaterSites.size());
            float nearestKnownWater = std::numeric_limits<float>::infinity();
            for (const int site : survivor.knownWaterSites) {
                if (site < 0 || site >= static_cast<int>(w.loot.size()) ||
                    w.loot[site].waterStock <= 0) continue;
                nearestKnownWater = std::min(nearestKnownWater,
                    std::sqrt(dist2XY(survivor.pos, w.loot[site].pos)));
            }
            if (!std::isfinite(nearestKnownWater)) {
                ++access.noKnownStock;
            } else {
                access.nearestDistanceM += nearestKnownWater;
                if (nearestKnownWater <= 1000.f) ++access.knownUnder1Km;
                else if (nearestKnownWater <= 5000.f) ++access.knownUnder5Km;
                else if (nearestKnownWater <= 15000.f) ++access.knownUnder15Km;
                else ++access.knownFarther;
            }
        };
        for (const Survivor& survivor : w.sv) {
            if (!survivor.alive) continue;
            addAccess(allLiving, survivor);
            if (survivor.hydrationReserveDays <= 0.f) addAccess(depleted, survivor);
        }
        auto printWaterAccess = [](const char* label, const WaterAccess& access) {
            std::printf("          %s people %llu | carrying/home stock/current building %llu/%llu/%llu | known-water sites avg/max %.1f/%llu | nearest known stocked site <1/<5/<15/>15km/no stock %llu/%llu/%llu/%llu/%llu | mean nearest %.0fm\n",
                label, static_cast<unsigned long long>(access.people),
                static_cast<unsigned long long>(access.carrying),
                static_cast<unsigned long long>(access.homeStock),
                static_cast<unsigned long long>(access.currentBuilding),
                access.people ? static_cast<double>(access.knownWaterLocations) / access.people : 0.0,
                static_cast<unsigned long long>(access.maxKnownWaterLocations),
                static_cast<unsigned long long>(access.knownUnder1Km),
                static_cast<unsigned long long>(access.knownUnder5Km),
                static_cast<unsigned long long>(access.knownUnder15Km),
                static_cast<unsigned long long>(access.knownFarther),
                static_cast<unsigned long long>(access.noKnownStock),
                access.people > access.noKnownStock
                    ? access.nearestDistanceM / (access.people - access.noKnownStock) : 0.0);
        };
        std::printf("WATER ACCESS (final snapshot; source stock may be outside a household):\n");
        printWaterAccess("living", allLiving);
        printWaterAccess("reserve=0", depleted);

        struct FoodAccess {
            std::uint64_t people = 0, carrying = 0, homeStock = 0;
            std::uint64_t knownUnder1Km = 0, knownUnder5Km = 0, knownUnder15Km = 0;
            std::uint64_t knownFarther = 0, noKnownStock = 0;
        } depletedFood;
        for (const Survivor& survivor : w.sv) {
            if (!survivor.alive || survivor.nutritionReserveDays > 0.f) continue;
            ++depletedFood.people;
            depletedFood.carrying += survivor.food > 0;
            depletedFood.homeStock += survivor.homeSite >= 0 &&
                survivor.homeSite < static_cast<int>(w.loot.size()) &&
                w.loot[survivor.homeSite].stock > 0;
            float nearestKnownFood = std::numeric_limits<float>::infinity();
            for (const int site : survivor.knownFoodSites) {
                if (site < 0 || site >= static_cast<int>(w.loot.size()) ||
                    w.loot[site].stock <= 0) continue;
                nearestKnownFood = std::min(nearestKnownFood,
                    std::sqrt(dist2XY(survivor.pos, w.loot[site].pos)));
            }
            if (!std::isfinite(nearestKnownFood)) ++depletedFood.noKnownStock;
            else if (nearestKnownFood <= 1000.f) ++depletedFood.knownUnder1Km;
            else if (nearestKnownFood <= 5000.f) ++depletedFood.knownUnder5Km;
            else if (nearestKnownFood <= 15000.f) ++depletedFood.knownUnder15Km;
            else ++depletedFood.knownFarther;
        }
        std::printf("FOOD ACCESS (living people with zero food reserve): %llu | carrying/home stock %llu/%llu | nearest known stocked source <1/<5/<15/>15km/no stock %llu/%llu/%llu/%llu/%llu\n",
            static_cast<unsigned long long>(depletedFood.people),
            static_cast<unsigned long long>(depletedFood.carrying),
            static_cast<unsigned long long>(depletedFood.homeStock),
            static_cast<unsigned long long>(depletedFood.knownUnder1Km),
            static_cast<unsigned long long>(depletedFood.knownUnder5Km),
            static_cast<unsigned long long>(depletedFood.knownUnder15Km),
            static_cast<unsigned long long>(depletedFood.knownFarther),
            static_cast<unsigned long long>(depletedFood.noKnownStock));
    }
    std::printf("FARM INPUT seed units sites/carry %llu/%llu/%llu - open %.4f = %.2f | start %llu - used %llu - open %.4f = %.2f (delta %.6f) | feed units %llu/%llu/%llu - open %.4f = %.2f | start %llu - used %llu - open %.4f = %.2f (delta %.6f)\n",
                static_cast<unsigned long long>(r.seedAtSites),
                static_cast<unsigned long long>(r.seedCarryByAlive),
                static_cast<unsigned long long>(r.seedCarryByDead),
                r.seedUseRemainderAtSites, seedsNow,
                static_cast<unsigned long long>(initialSeeds),
                static_cast<unsigned long long>(r.farmSeedUnitsConsumed),
                r.seedUseRemainderAtSites, seedsExpected, seedsBalanceDelta,
                static_cast<unsigned long long>(r.feedAtSites),
                static_cast<unsigned long long>(r.feedCarryByAlive),
                static_cast<unsigned long long>(r.feedCarryByDead),
                r.feedUseRemainderAtSites, feedNow,
                static_cast<unsigned long long>(initialFeed),
                static_cast<unsigned long long>(r.farmFeedUnitsConsumed),
                r.feedUseRemainderAtSites, feedExpected, feedBalanceDelta);
    std::printf("          supplier transfers: seed collected/delivered %llu/%llu | feed collected/delivered %llu/%llu\n",
                static_cast<unsigned long long>(r.farmSeedsCollected),
                static_cast<unsigned long long>(r.farmSeedsDelivered),
                static_cast<unsigned long long>(r.farmFeedCollected),
                static_cast<unsigned long long>(r.farmFeedDelivered));
    std::uint64_t cropSites = 0, cropLow = 0, cropEmpty = 0;
    std::uint64_t poultrySites = 0, poultryLow = 0, poultryEmpty = 0, poultryWithoutLivestock = 0;
    std::uint64_t seedSuppliers = 0, feedSuppliers = 0;
    std::uint64_t seedSupplierStock = 0, feedSupplierStock = 0;
    for (const Loot& site : w.loot) {
        if (site.type == SiteType::Farm) {
            ++cropSites;
            const float reserve = std::max(1.f, site.dailyFoodProduction * 1.30f *
                FARM_RESTOCK_RESERVE_SHIFTS / FARM_SEED_MEALS_PER_UNIT);
            if (site.seedStock <= reserve) ++cropLow;
            if (site.seedStock <= 0) ++cropEmpty;
        } else if (site.type == SiteType::PoultryFarm) {
            ++poultrySites;
            if (site.livestock <= 0) ++poultryWithoutLivestock;
            else {
                const float reserve = site.dailyFoodProduction * 1.30f *
                    POULTRY_FEED_UNITS_PER_MEAL * FARM_RESTOCK_RESERVE_SHIFTS;
                if (site.feedStock <= reserve) ++poultryLow;
                if (site.feedStock <= 0) ++poultryEmpty;
            }
        } else if (site.type == SiteType::FarmSupply) {
            ++seedSuppliers;
            seedSupplierStock += static_cast<std::uint64_t>(std::max(0, site.seedStock));
        } else if (site.type == SiteType::FeedStore) {
            ++feedSuppliers;
            feedSupplierStock += static_cast<std::uint64_t>(std::max(0, site.feedStock));
        }
    }
    std::uint64_t assignedFarmWorkers = 0, activeFarmWorkers = 0;
    std::uint64_t farmResupplyTrips = 0, farmWorkersCarryingInputs = 0;
    std::uint64_t farmWorkersOnShift = 0, farmWorkersAtWork = 0;
    std::array<std::uint64_t, N_ACTIONS> farmWorkerActions{};
    std::array<std::uint64_t, N_ACTIONS> farmWorkersOnShiftActions{};
    const unsigned farmReportHour = w.hourOfDay();
    for (const Survivor& survivor : w.sv) {
        if (!survivor.alive) continue;
        const Loot* farm = assignedFarm(w, survivor);
        if (!farm) continue;
        ++assignedFarmWorkers;
        const std::size_t action = static_cast<std::size_t>(survivor.cur);
        if (action < farmWorkerActions.size()) ++farmWorkerActions[action];
        if (survivor.cur == Action::Work) ++activeFarmWorkers;
        const bool onShift = !survivor.crisisEvacuating &&
            (survivor.nightShift
                ? (farmReportHour >= survivor.shiftStartHour || farmReportHour < survivor.shiftEndHour)
                : (farmReportHour >= survivor.shiftStartHour && farmReportHour < survivor.shiftEndHour));
        if (onShift) {
            ++farmWorkersOnShift;
            if (action < farmWorkersOnShiftActions.size()) ++farmWorkersOnShiftActions[action];
            if (dist2XY(survivor.pos, farm->pos) <= 100.f) ++farmWorkersAtWork;
        }
        if (survivor.cur == Action::Scavenge && survivor.farmInputTargetSite >= 0)
            ++farmResupplyTrips;
        if (survivor.seedItems > 0 || survivor.feedItems > 0)
            ++farmWorkersCarryingInputs;
    }
    std::printf("FARM OPS   crop sites %llu (low/empty %llu/%llu) | poultry sites %llu (low/empty %llu/%llu, no livestock %llu)\n",
                static_cast<unsigned long long>(cropSites),
                static_cast<unsigned long long>(cropLow),
                static_cast<unsigned long long>(cropEmpty),
                static_cast<unsigned long long>(poultrySites),
                static_cast<unsigned long long>(poultryLow),
                static_cast<unsigned long long>(poultryEmpty),
                static_cast<unsigned long long>(poultryWithoutLivestock));
    std::printf("           alive farm workers assigned/working/resupply/carrying %llu/%llu/%llu/%llu | suppliers seed=%llu (%llu units) feed=%llu (%llu units)\n",
                static_cast<unsigned long long>(assignedFarmWorkers),
                static_cast<unsigned long long>(activeFarmWorkers),
                static_cast<unsigned long long>(farmResupplyTrips),
                static_cast<unsigned long long>(farmWorkersCarryingInputs),
                static_cast<unsigned long long>(seedSuppliers),
                static_cast<unsigned long long>(seedSupplierStock),
                static_cast<unsigned long long>(feedSuppliers),
                static_cast<unsigned long long>(feedSupplierStock));
    auto printFarmActionCounts = [](const char* label,
                                    const std::array<std::uint64_t, N_ACTIONS>& counts) {
        std::printf("           %s", label);
        for (std::size_t action = 0; action < counts.size(); ++action)
            if (counts[action] > 0)
                std::printf(" %s=%llu", ACTION_NAME[action],
                            static_cast<unsigned long long>(counts[action]));
        std::printf("\n");
    };
    std::printf("           farm shift attendance on-shift/at-work %llu/%llu | ",
                static_cast<unsigned long long>(farmWorkersOnShift),
                static_cast<unsigned long long>(farmWorkersAtWork));
    printFarmActionCounts("all:", farmWorkerActions);
    printFarmActionCounts("on-shift actions:", farmWorkersOnShiftActions);
    std::uint64_t armedSurvivors = 0, meleeArmed = 0, carriedRounds = 0;
    std::uint64_t siteMelee = 0, siteWeapons = 0, siteRounds = 0, siteMedical = 0, siteTools = 0, siteMaterials = 0;
    for (const Survivor& s : w.sv) {
        if (s.alive && s.weapon != WeaponKind::None) ++armedSurvivors;
        if (s.alive && isMelee(s.weapon)) ++meleeArmed;
        if (s.alive) carriedRounds += static_cast<std::uint64_t>(std::max(0, s.ammunition));
    }
    for (const Loot& site : w.loot) {
        siteWeapons += static_cast<std::uint64_t>(std::max(0, site.weaponStock));
        siteMelee += static_cast<std::uint64_t>(std::max(0, site.meleeStock));
        siteRounds += static_cast<std::uint64_t>(std::max(0, site.ammunitionStock));
        siteMedical += static_cast<std::uint64_t>(std::max(0, site.medicalStock));
        siteTools += static_cast<std::uint64_t>(std::max(0, site.toolStock));
        siteMaterials += static_cast<std::uint64_t>(std::max(0, site.buildingMaterialStock));
    }
    std::printf("SUPPLIES  armed survivors %llu (melee %llu) | rounds carried/site %llu/%llu | weapons/melee at sites %llu/%llu | medical/tools/materials at sites %llu/%llu/%llu\n",
                static_cast<unsigned long long>(armedSurvivors),
                static_cast<unsigned long long>(meleeArmed),
                static_cast<unsigned long long>(carriedRounds),
                static_cast<unsigned long long>(siteRounds),
                static_cast<unsigned long long>(siteWeapons),
                static_cast<unsigned long long>(siteMelee),
                static_cast<unsigned long long>(siteMedical),
                static_cast<unsigned long long>(siteTools),
                static_cast<unsigned long long>(siteMaterials));
    std::printf("          scavenged weapons/melee/ammo/medical/tools %llu/%llu/%llu/%llu/%llu | melee weapons broken %llu\n",
                static_cast<unsigned long long>(w.weaponsScavenged),
                static_cast<unsigned long long>(w.meleeWeaponsScavenged),
                static_cast<unsigned long long>(w.ammunitionScavenged),
                static_cast<unsigned long long>(w.medicalItemsScavenged),
                static_cast<unsigned long long>(w.toolsScavenged),
                static_cast<unsigned long long>(w.meleeWeaponsBroken));
    const std::size_t activeFoodPlans = static_cast<std::size_t>(std::count_if(
        w.sv.begin(), w.sv.end(), [](const Survivor& s) { return s.alive && s.foodTargetSite >= 0; }));
    const double population = w.sv.empty() ? 1.0 : static_cast<double>(w.sv.size());
    const double survivorUpdatesPerPerson = static_cast<double>(w.survivorThinkEvents) / population;
    const double intervalUpdatesPerPerson = static_cast<double>(intervalSurvivorEvents) / population;
    std::printf("FOOD PLAN active %zu | started %llu | stalled/failed %llu\n",
                activeFoodPlans,
                static_cast<unsigned long long>(w.foodRestockPlansStarted),
                static_cast<unsigned long long>(w.foodRestockPlansFailed));
    std::printf("AI        survivor updates %llu total (%.1f/person; +%llu this interval, %.2f/person) / %zu people | zombie updates %llu (+%llu this interval) / %zu records | background interval %llu sim-seconds\n",
                static_cast<unsigned long long>(w.survivorThinkEvents),
                survivorUpdatesPerPerson,
                static_cast<unsigned long long>(intervalSurvivorEvents),
                intervalUpdatesPerPerson,
                w.sv.size(),
                static_cast<unsigned long long>(w.zombieThinkEvents),
                static_cast<unsigned long long>(intervalZombieEvents), w.zb.size(),
                static_cast<unsigned long long>(w.backgroundIntervalSeconds));
    printScheduleMetrics("survivor", w.survivorScheduleMetrics);
    printScheduleMetrics("zombie", w.zombieScheduleMetrics);
    printPhaseTimings(w.phaseTimings);
    printActionMetrics(w);
    printKnowledgeMetrics(w);
}

static Result run(unsigned seed, bool verbose, std::uint64_t durationSeconds,
                  int survivorCount, int zombieCount, int lootSpots, bool county,
                  GroundZeroOrigin origin, int indexCases, bool outbreakEnabled = true,
                  const char* mapPath = nullptr,
                  std::uint64_t backgroundIntervalSeconds = SECONDS_PER_HOUR,
                  const char* eventsPath = nullptr,
                  const char* snapshotPath = nullptr,
                  const char* timelinePath = nullptr,
                  std::uint64_t requestedTimelineInterval = 0) {
    World w = county ? makeCountyWorld(seed, survivorCount, origin, indexCases, outbreakEnabled,
                                     g_outbreakDelaySeconds, g_supplyEnabled)
                     : makeWorld(seed, survivorCount, zombieCount, lootSpots);
    w.backgroundIntervalSeconds = std::clamp<std::uint64_t>(
        backgroundIntervalSeconds, 60, 6 * SECONDS_PER_HOUR);
    if (county && zombieCount > 0) {
        for (int i = 0; i < zombieCount; ++i)
            w.zb.push_back(makeZombie(w, {w.rnd(0.f, WORLD_WIDTH_M), w.rnd(0.f, WORLD_HEIGHT_M)}, ZType::Walker));
        w.zombieGrid.build(w.zb);
    }
    std::uint64_t initialFood = 0;
    std::uint64_t initialWater = 0;
    std::uint64_t initialSeeds = 0;
    std::uint64_t initialFeed = 0;
    for (const Loot& site : w.loot) initialFood += static_cast<std::uint64_t>(std::max(0, site.stock));
    for (const Loot& site : w.loot) {
        initialWater += static_cast<std::uint64_t>(std::max(0, site.waterStock));
        initialSeeds += static_cast<std::uint64_t>(std::max(0, site.seedStock));
        initialFeed += static_cast<std::uint64_t>(std::max(0, site.feedStock));
    }
    for (const Survivor& person : w.sv) {
        initialFood += static_cast<std::uint64_t>(std::max(0, person.food));
        initialWater += static_cast<std::uint64_t>(std::max(0, person.water));
    }
    const std::uint64_t initialZombieCount = w.zb.size();
    const std::uint64_t simulationStartSeconds = w.simSeconds;
    std::ofstream eventOutput;
    bool streamingEvents = false;
    if (eventsPath) {
        eventOutput.open(eventsPath, std::ios::binary | std::ios::trunc);
        if (eventOutput) {
            eventOutput << std::setprecision(9)
                << "{\"record\":\"header\",\"schema\":4,\"streaming\":true,\"seed\":" << w.seed
                << ",\"sim_start_seconds\":" << w.simSeconds
                << ",\"initial_entity_count\":" << w.entities.size() << "}\n";
            for (const EntityRecord& entity : w.entities.all())
                eventOutput << "{\"record\":\"entity\",\"id\":" << entity.id.value
                    << ",\"kind\":\"" << entityKindName(entity.kind) << "\""
                    << ",\"component_index\":" << entity.componentIndex << "}\n";
            for (std::size_t i = 0; i < w.eventHistory.size(); ++i) {
                const World::Event* event = w.recentEvent(i);
                if (event) writeEventRecord(eventOutput, *event);
            }
            eventOutput.flush();
            if (eventOutput) {
                w.eventStream = &eventOutput;
                streamingEvents = true;
            }
        }
        if (!streamingEvents)
            std::fprintf(stderr, "Could not start event stream: %s\n", eventsPath);
    }
    std::ofstream timelineOutput;
    std::uint64_t timelineInterval = requestedTimelineInterval;
    if (timelinePath) {
        if (timelineInterval == 0) {
            timelineInterval = durationSeconds <= 3600
                ? 5 * SECONDS_PER_MINUTE
                : (durationSeconds <= 14 * SECONDS_PER_DAY
                    ? SECONDS_PER_HOUR : SECONDS_PER_DAY);
        }
        timelineOutput.open(timelinePath, std::ios::binary | std::ios::trunc);
        if (!timelineOutput) {
            std::fprintf(stderr, "Could not start timeline stream: %s\n", timelinePath);
        } else {
            writeTimelineHeader(timelineOutput, w);
            timelineOutput.flush();
        }
    }
    if (snapshotPath && !writeWorldSnapshotJsonl(w, snapshotPath))
        std::fprintf(stderr, "Could not write initial world snapshot: %s\n", snapshotPath);
    if (verbose && county) {
        const Loot* hospital = nullptr;
        for (const Loot& site : w.loot) if (site.type == SiteType::Hospital) { hospital = &site; break; }
        std::printf("Newton County baseline: population %zu, households %zu, sites %zu, roads %zu, index cases %d, first case %d, origin %s\n",
                    w.sv.size(), w.households.size(), w.loot.size(), w.roads.size(), w.initialInfectionCount, w.patientZero,
                    origin == GroundZeroOrigin::Hospital ? "hospital" : origin == GroundZeroOrigin::Home ? "home" : origin == GroundZeroOrigin::Workplace ? "workplace" : "street");
        std::printf("Index case ids:");
        for (const Survivor& s : w.sv) if (s.indexCase) std::printf(" %u", s.id);
        std::printf("\n");
        std::uint64_t familyLinks = 0, friendLinks = 0, coworkerLinks = 0;
        std::uint64_t classmateLinks = 0, neighborLinks = 0;
        for (const Survivor& s : w.sv) for (const Bond& bond : s.bonds) {
            familyLinks += (bond.flags & RelationshipFamily) != 0;
            friendLinks += (bond.flags & RelationshipFriend) != 0;
            coworkerLinks += (bond.flags & RelationshipCoworker) != 0;
            classmateLinks += (bond.flags & RelationshipClassmate) != 0;
            neighborLinks += (bond.flags & RelationshipNeighbor) != 0;
        }
        std::printf("Initial social graph: %llu family, %llu friend, %llu coworker, %llu classmate, %llu neighbor pairs (sparse directed edges)\n",
                    static_cast<unsigned long long>(familyLinks / 2),
                    static_cast<unsigned long long>(friendLinks / 2),
                    static_cast<unsigned long long>(coworkerLinks / 2),
                    static_cast<unsigned long long>(classmateLinks / 2),
                    static_cast<unsigned long long>(neighborLinks / 2));
        if (hospital) {
            int staff = 0, staffOnSite = 0, inpatients = 0;
            std::array<int, 8> staffByFloor{}, inpatientsByFloor{}, indexCasesByFloor{};
            for (const Survivor& s : w.sv) {
                if (s.workSite == hospital->id) {
                    ++staff;
                    if (dist2(s.pos, hospital->pos) < 6400.f) ++staffOnSite;
                    if (s.workFloor < staffByFloor.size()) ++staffByFloor[s.workFloor];
                }
                if (s.inpatient) {
                    ++inpatients;
                    if (s.hospitalFloor < inpatientsByFloor.size()) {
                        ++inpatientsByFloor[s.hospitalFloor];
                        if (s.indexCase) ++indexCasesByFloor[s.hospitalFloor];
                    }
                }
            }
            std::printf("Hospital: %s, %u floors / %d beds, %d staff (%d on site), %d inpatients; room-level geometry is abstract, entrance and stair routing are active\n",
                        hospital->name.c_str(), hospital->floorCount, hospital->bedCount,
                        staff, staffOnSite, inpatients);
            std::printf("Hospital floors floor:inpatients/staff/index-cases");
            const std::size_t floorCount = std::min<std::size_t>(hospital->floorCount,
                                                                  inpatientsByFloor.size());
            for (std::size_t floor = 0; floor < floorCount; ++floor)
                std::printf(" %zu:%d/%d/%d", floor, inpatientsByFloor[floor],
                            staffByFloor[floor], indexCasesByFloor[floor]);
            std::printf("\n");
        }
    }
    // Keep long batch runs observable without printing every short event.
    // Hourly snapshots make multi-day progress visible; larger runs retain
    // six-hour summaries to limit console and log overhead.
    const std::uint64_t reportInterval = durationSeconds <= 3600
        ? 5 * SECONDS_PER_MINUTE
        : (durationSeconds <= 14 * SECONDS_PER_DAY ? SECONDS_PER_HOUR : 6 * SECONDS_PER_HOUR);
    const std::uint64_t endSeconds = w.simSeconds + durationSeconds;
    const auto simStart = std::chrono::steady_clock::now();
    auto lastSnapshotWall = simStart;
    std::uint64_t lastSnapshotSim = simulationStartSeconds;
    std::uint64_t lastSnapshotSurvivorEvents = 0, lastSnapshotZombieEvents = 0;
    std::uint64_t nextTimelineFrame = timelineOutput.is_open()
        ? w.simSeconds + timelineInterval : std::numeric_limits<std::uint64_t>::max();
    std::uint64_t lastTimelineFrame = std::numeric_limits<std::uint64_t>::max();
    if (timelineOutput.is_open()) {
        writeTimelineFrame(timelineOutput, w, summarize(w));
        timelineOutput.flush();
        if (streamingEvents) eventOutput.flush();
        lastTimelineFrame = w.simSeconds;
    }
    while (w.simSeconds < endSeconds) {
        std::uint64_t stopAt = endSeconds;
        if (verbose) {
            const std::uint64_t nextReport = (w.simSeconds / reportInterval + 1) * reportInterval;
            stopAt = std::min(stopAt, nextReport);
        }
        stopAt = std::min(stopAt, nextTimelineFrame);
        step(w, stopAt);
        if (timelineOutput.is_open() && w.simSeconds >= nextTimelineFrame) {
            writeTimelineFrame(timelineOutput, w, summarize(w));
            timelineOutput.flush();
            if (streamingEvents) eventOutput.flush();
            lastTimelineFrame = w.simSeconds;
            nextTimelineFrame = w.simSeconds + timelineInterval;
        }
        if (verbose && w.simSeconds % reportInterval == 0) {
            Result sample = summarize(w);
            const auto reportWall = std::chrono::steady_clock::now();
            const double wallElapsed = std::chrono::duration<double>(reportWall - simStart).count();
            const double intervalWall = std::chrono::duration<double>(reportWall - lastSnapshotWall).count();
            printSnapshot(w, sample, initialFood, initialWater, initialSeeds, initialFeed,
                          initialZombieCount, wallElapsed,
                          w.simSeconds - simulationStartSeconds, intervalWall,
                          w.simSeconds - lastSnapshotSim,
                          w.survivorThinkEvents - lastSnapshotSurvivorEvents,
                          w.zombieThinkEvents - lastSnapshotZombieEvents);
            lastSnapshotWall = reportWall;
            lastSnapshotSim = w.simSeconds;
            lastSnapshotSurvivorEvents = w.survivorThinkEvents;
            lastSnapshotZombieEvents = w.zombieThinkEvents;
            std::fflush(stdout);
            if (streamingEvents) eventOutput.flush();
        }
    }
    Result result = summarize(w);
    if (timelineOutput.is_open() && lastTimelineFrame != w.simSeconds) {
        writeTimelineFrame(timelineOutput, w, result);
        timelineOutput.flush();
        if (streamingEvents) eventOutput.flush();
        lastTimelineFrame = w.simSeconds;
    }
    if (timelineOutput.is_open()) {
        timelineOutput << "{\"record\":\"footer\",\"sim_seconds\":" << w.simSeconds
                       << ",\"frames_complete\":true}\n";
        timelineOutput.flush();
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - simStart).count();
    int tc[(int)ZType::COUNT] = {0};
    for (const auto& z : w.zb) if (z.alive) tc[(int)z.type]++;

    if (verbose) {
        // Who survives? Compare traits of the living and the dead.
        const char* tn[8] = {"courage", "empathy", "aggression", "caution", "sociability", "greed", "fitness", "awareness"};
        float sa[8] = {0}, sd[8] = {0}; int nA = 0, nD = 0;
        for (auto& s : w.sv) {
            const float v[8] = {s.t.courage, s.t.empathy, s.t.aggression, s.t.caution, s.t.sociability, s.t.greed, s.t.fitness, s.t.awareness};
            for (int k = 0; k < 8; k++) (s.alive ? sa : sd)[k] += v[k];
            (s.alive ? nA : nD)++;
        }
        std::printf("\nFinal: %d alive, %d dead (seed %u) | zombies alive: %d (walkers %d, runners %d, brutes %d) | zombies killed: %ld\n",
                    result.alive, static_cast<int>(w.sv.size()) - result.alive, seed, result.zombies, tc[0], tc[1], tc[2], w.kills);
        if (nA && nD) {
            std::printf("\nTrait averages    alive   dead\n");
            for (int k = 0; k < 8; k++) std::printf("  %-12s    %.2f    %.2f\n", tn[k], sa[k] / nA, sd[k] / nD);
        }
        std::printf("\nSimulation clock: day %llu, %02u:%02u (%s, daylight %.2f)\n",
                    static_cast<unsigned long long>(w.dayNumber() + 1), w.hourOfDay(), w.minuteOfHour(),
                    DAY_PHASE_NAME[static_cast<int>(w.dayPhase())], w.daylight());
        const auto finalWall = std::chrono::steady_clock::now();
        const double finalIntervalWall = std::chrono::duration<double>(finalWall - lastSnapshotWall).count();
        printSnapshot(w, result, initialFood, initialWater, initialSeeds, initialFeed,
                      initialZombieCount, elapsed,
                      w.simSeconds - simulationStartSeconds, finalIntervalWall,
                      w.simSeconds - lastSnapshotSim,
                      w.survivorThinkEvents - lastSnapshotSurvivorEvents,
                      w.zombieThinkEvents - lastSnapshotZombieEvents, true);
#ifdef _OPENMP
        std::printf("OpenMP worker threads: %d\n", omp_get_max_threads());
#else
        std::printf("OpenMP worker threads: 1 (serial build)\n");
#endif
        long ts = 0, tz = 0; for (auto v : w.actionTicks) ts += v; for (auto v : w.zActionTicks) tz += v;
        std::printf("\nSurvivor time per action:\n");
        for (int a = 0; a < N_ACTIONS; a++) std::printf("  %-12s %5.1f%%\n", ACTION_NAME[a], ts ? 100.0 * w.actionTicks[a] / ts : 0.0);
        std::printf("\nSurvivor action results (calls / progress / no-target / no-resource / no-effect):\n");
        for (int a = 0; a < N_ACTIONS; a++) {
            const ActionCounters& c = w.survivorActionOutcomes[a];
            std::printf("  %-12s %llu / %llu / %llu / %llu / %llu\n", ACTION_NAME[a],
                static_cast<unsigned long long>(c.invocations),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::Progress)]),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoTarget)]),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoResource)]),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoEffect)]));
        }
        std::printf("\nZombie time per action:\n");
        for (int a = 0; a < N_ZACTIONS; a++) std::printf("  %-12s %5.1f%%\n", ZACTION_NAME[a], tz ? 100.0 * w.zActionTicks[a] / tz : 0.0);
        std::printf("\nZombie action results (calls / progress / no-target / no-resource / no-effect):\n");
        for (int a = 0; a < N_ZACTIONS; a++) {
            const ActionCounters& c = w.zombieActionOutcomes[a];
            std::printf("  %-12s %llu / %llu / %llu / %llu / %llu\n", ZACTION_NAME[a],
                static_cast<unsigned long long>(c.invocations),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::Progress)]),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoTarget)]),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoResource)]),
                static_cast<unsigned long long>(c.outcomes[static_cast<int>(ActionOutcome::NoEffect)]));
        }
    }
    if (mapPath) {
        writeMapSvg(w, mapPath, true);
        if (verbose) std::printf("Map snapshot: %s\n", mapPath);
    }
    if (eventsPath) {
        if (streamingEvents) {
            w.eventStream = nullptr;
            eventOutput << std::setprecision(9)
                << "{\"record\":\"footer\",\"sim_seconds\":" << w.simSeconds
                << ",\"entity_count\":" << w.entities.size()
                << ",\"total_events\":" << w.totalEventsRecorded
                << ",\"retained_events\":" << w.eventHistory.size()
                << ",\"older_events_omitted_from_memory\":"
                << (w.totalEventsRecorded - w.eventHistory.size()) << "}\n";
            eventOutput.flush();
            if (!eventOutput) {
                std::fprintf(stderr, "Failed while writing event stream: %s\n", eventsPath);
            } else if (verbose) {
                std::printf("Event stream: %s (complete: %llu events)\n", eventsPath,
                            static_cast<unsigned long long>(w.totalEventsRecorded));
            }
        } else if (!writeEventsJsonl(w, eventsPath)) {
            std::fprintf(stderr, "Could not write event stream: %s\n", eventsPath);
        } else if (verbose) {
            std::printf("Event stream: %s (%zu retained of %llu events)\n", eventsPath,
                        w.eventHistory.size(), static_cast<unsigned long long>(w.totalEventsRecorded));
        }
    }
    if (snapshotPath) {
        if (!writeWorldSnapshotJsonl(w, snapshotPath)) {
            std::fprintf(stderr, "Could not write world snapshot: %s\n", snapshotPath);
        } else if (verbose) {
            std::printf("World snapshot: %s (%zu survivors, %zu zombie records, %zu sites)\n",
                        snapshotPath, w.sv.size(), w.zb.size(), w.loot.size());
        }
    }
    return result;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--clock-check") {
        const bool valid = SECONDS_PER_DAY == 86400 &&
            daylightAt(0) == 0.f && daylightAt(6 * SECONDS_PER_HOUR) > 0.f &&
            daylightAt(7 * SECONDS_PER_HOUR) == 1.f &&
            daylightAt(12 * SECONDS_PER_HOUR) == 1.f &&
            daylightAt(18 * SECONDS_PER_HOUR) > 0.f &&
            daylightAt(19 * SECONDS_PER_HOUR) == 0.f &&
            dayPhaseAt(0) == DayPhase::Night &&
            dayPhaseAt(6 * SECONDS_PER_HOUR) == DayPhase::Dawn &&
            dayPhaseAt(12 * SECONDS_PER_HOUR) == DayPhase::Day &&
            dayPhaseAt(18 * SECONDS_PER_HOUR) == DayPhase::Dusk;
        std::printf("Clock check: %s\n", valid ? "PASS" : "FAIL");
        return valid ? 0 : 1;
    }
    std::uint64_t durationSeconds = SECONDS_PER_DAY;
    int survivorCount = DEFAULT_COUNTY_POPULATION, zombieCount = 0, lootSpots = N_LOOT;
    int indexCases = 0;
    unsigned seed = 1337;
    int runs = 1;
    bool haveSeed = false, county = true;
    bool mapOnly = false;
    bool outbreakEnabled = true;
    int threadCount = 0;
    std::uint64_t backgroundIntervalSeconds = SECONDS_PER_HOUR;
    GroundZeroOrigin origin = GroundZeroOrigin::Hospital;
    std::string mapPath;
    std::string mapDataPath;
    std::string eventsPath;
    std::string snapshotPath;
    std::string timelinePath;
    std::uint64_t timelineIntervalSeconds = 0;
    auto usage = [&]() {
        std::fprintf(stderr, "Usage: zombie_sim [--population N] [--threads N] [--background-interval SECONDS] [--days N | --hours N | --seconds N] [--origin hospital|home|workplace|street] [--no-outbreak | --index-cases 1..8 (default: seed-selected 1..8)] [--outbreak-day N (run normal life for N days first)] [--no-supply (old finite-stock model)] [--zombies N] [--map FILE.svg] [--map-only --map-data FILE.jsonl] [--snapshot FILE.jsonl] [--events FILE.jsonl] [--timeline FILE.jsonl] [--timeline-interval SECONDS] [--legacy --survivors N --loot N] [seed] [runs]\n");
    };
    for (int i = 1; i < argc; i++) {
        const std::string arg(argv[i]);
        if (arg == "--days" && i + 1 < argc) {
            const auto days = std::strtoull(argv[++i], nullptr, 10);
            durationSeconds = days * SECONDS_PER_DAY;
        } else if (arg == "--hours" && i + 1 < argc) {
            durationSeconds = std::strtoull(argv[++i], nullptr, 10) * SECONDS_PER_HOUR;
        } else if (arg == "--seconds" && i + 1 < argc) {
            durationSeconds = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--population" && i + 1 < argc) {
            survivorCount = std::atoi(argv[++i]); county = true;
        } else if (arg == "--threads" && i + 1 < argc) {
            threadCount = std::atoi(argv[++i]);
        } else if (arg == "--background-interval" && i + 1 < argc) {
            backgroundIntervalSeconds = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--survivors" && i + 1 < argc) {
            survivorCount = std::atoi(argv[++i]);
        } else if (arg == "--legacy") {
            county = false;
            if (survivorCount == DEFAULT_COUNTY_POPULATION) survivorCount = N_SURVIVORS;
            if (zombieCount == 0) zombieCount = N_ZOMBIES;
        } else if (arg == "--zombies" && i + 1 < argc) {
            zombieCount = std::atoi(argv[++i]);
        } else if (arg == "--index-cases" && i + 1 < argc) {
            indexCases = std::atoi(argv[++i]);
        } else if (arg == "--no-outbreak") {
            outbreakEnabled = false;
        } else if (arg == "--outbreak-day" && i + 1 < argc) {
            g_outbreakDelaySeconds = std::strtoull(argv[++i], nullptr, 10) * SECONDS_PER_DAY;
        } else if (arg == "--no-supply") {
            g_supplyEnabled = false;
        } else if (arg == "--map-only") {
            mapOnly = true;
        } else if (arg == "--loot" && i + 1 < argc) {
            lootSpots = std::atoi(argv[++i]);
        } else if (arg == "--origin" && i + 1 < argc) {
            const std::string value(argv[++i]);
            if (value == "hospital") origin = GroundZeroOrigin::Hospital;
            else if (value == "home") origin = GroundZeroOrigin::Home;
            else if (value == "workplace") origin = GroundZeroOrigin::Workplace;
            else if (value == "street") origin = GroundZeroOrigin::Street;
            else { usage(); return 2; }
        } else if (arg == "--map" && i + 1 < argc) {
            mapPath = argv[++i];
        } else if (arg == "--map-data" && i + 1 < argc) {
            mapDataPath = argv[++i];
        } else if (arg == "--events" && i + 1 < argc) {
            eventsPath = argv[++i];
        } else if (arg == "--snapshot" && i + 1 < argc) {
            snapshotPath = argv[++i];
        } else if (arg == "--timeline" && i + 1 < argc) {
            timelinePath = argv[++i];
        } else if (arg == "--timeline-interval" && i + 1 < argc) {
            timelineIntervalSeconds = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--help" || arg == "-h") {
            usage(); return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            usage(); return 2;
        } else if (!haveSeed) {
            seed = static_cast<unsigned>(std::strtoul(argv[i], nullptr, 10));
            haveSeed = true;
        } else {
            runs = std::atoi(argv[i]);
        }
    }
    if ((durationSeconds == 0 && !mapOnly) || survivorCount < 0 || zombieCount < 0 || lootSpots < 0 || runs < 1 || threadCount < 0 ||
        indexCases < 0 || indexCases > 8 ||
        backgroundIntervalSeconds < 60 || backgroundIntervalSeconds > 6 * SECONDS_PER_HOUR ||
        (timelineIntervalSeconds != 0 && timelineIntervalSeconds < 60) ||
        (runs > 1 && (!eventsPath.empty() || !snapshotPath.empty() || !mapDataPath.empty() || !timelinePath.empty())) ||
        (mapOnly && (!county || runs > 1 || !eventsPath.empty() || !timelinePath.empty())) ||
        (!mapDataPath.empty() && !mapOnly)) {
        usage();
        return 2;
    }
    if (mapOnly) {
        World world = makeCountyWorld(seed, survivorCount, origin, indexCases, outbreakEnabled);
        if (!mapPath.empty()) writeMapSvg(world, mapPath.c_str(), true);
        if (!snapshotPath.empty() && !writeWorldSnapshotJsonl(world, snapshotPath.c_str())) {
            std::fprintf(stderr, "Could not write map snapshot: %s\n", snapshotPath.c_str());
            return 1;
        }
        if (!mapDataPath.empty() && !writeCountyMapJsonl(world, mapDataPath.c_str())) {
            std::fprintf(stderr, "Could not write map data: %s\n", mapDataPath.c_str());
            return 1;
        }
        std::printf("County map export: seed %u, population %zu, communities %zu, road nodes %zu, road segments %zu, sites %zu\n",
                    seed, world.sv.size(), world.communities.size(), world.roadNodes.size(),
                    world.roads.size(), world.loot.size());
        if (!mapPath.empty()) std::printf("SVG map: %s\n", mapPath.c_str());
        if (!snapshotPath.empty()) std::printf("Map snapshot: %s\n", snapshotPath.c_str());
        if (!mapDataPath.empty()) std::printf("Map data: %s\n", mapDataPath.c_str());
        return 0;
    }
#ifdef _OPENMP
    if (threadCount > 0) omp_set_num_threads(threadCount);
#else
    if (threadCount > 1) std::fprintf(stderr, "OpenMP is unavailable in this build; using one thread.\n");
#endif
    if (runs <= 1) { run(seed, true, durationSeconds, survivorCount, zombieCount, lootSpots, county, origin, indexCases, outbreakEnabled,
                         mapPath.empty() ? nullptr : mapPath.c_str(), backgroundIntervalSeconds,
                         eventsPath.empty() ? nullptr : eventsPath.c_str(),
                         snapshotPath.empty() ? nullptr : snapshotPath.c_str(),
                         timelinePath.empty() ? nullptr : timelinePath.c_str(),
                         timelineIntervalSeconds); return 0; }
    // Batch mode runs consecutive seeds with the same scenario and duration.
    long total = 0;
    double hungerTotal = 0.0;
    double thirstTotal = 0.0;
    double reserveTotal = 0.0;
    double hydrationReserveTotal = 0.0;
    std::uint64_t hungerSamples = 0;
    std::uint64_t starvationDeaths = 0, dehydrationDeaths = 0, zombieDeaths = 0, infectionDeaths = 0;
    std::uint64_t foodCollected = 0, foodEaten = 0, waterCollected = 0, waterDrunk = 0, waterProduced = 0;
    for (int r = 0; r < runs; r++) {
        Result res = run(seed + r, false, durationSeconds, survivorCount, zombieCount, lootSpots, county, origin, indexCases, outbreakEnabled,
                         nullptr, backgroundIntervalSeconds, nullptr, nullptr, nullptr, 0);
        std::printf("seed %u: survivors %d, zombies %d, infected %d, hunger/thirst %.3f/%.3f, food/water reserve %.1f/%.1f days, HP %.3f, deaths starvation/dehydration/zombie/infection %llu/%llu/%llu/%llu, bites/reanimations %llu/%llu, food collected/eaten/produced %llu/%llu/%llu, water collected/drunk/produced %llu/%llu/%llu\n",
                    seed + r, res.alive, res.zombies, res.infected, res.meanHunger, res.meanThirst,
                    res.meanReserveDays, res.meanHydrationReserveDays, res.meanHp,
                    static_cast<unsigned long long>(res.deaths[static_cast<int>(Survivor::DeathCause::Starvation)]),
                    static_cast<unsigned long long>(res.deaths[static_cast<int>(Survivor::DeathCause::Dehydration)]),
                    static_cast<unsigned long long>(res.deaths[static_cast<int>(Survivor::DeathCause::Zombie)]),
                    static_cast<unsigned long long>(res.deaths[static_cast<int>(Survivor::DeathCause::Infection)]),
                    static_cast<unsigned long long>(res.bites), static_cast<unsigned long long>(res.reanimations),
                    static_cast<unsigned long long>(res.foodCollected),
                    static_cast<unsigned long long>(res.foodEaten),
                    static_cast<unsigned long long>(res.foodProduced),
                    static_cast<unsigned long long>(res.waterCollected),
                    static_cast<unsigned long long>(res.waterDrunk),
                    static_cast<unsigned long long>(res.waterProduced));
        total += res.alive;
        hungerTotal += res.meanHunger * res.alive;
        thirstTotal += res.meanThirst * res.alive;
        reserveTotal += res.meanReserveDays * res.alive;
        hydrationReserveTotal += res.meanHydrationReserveDays * res.alive;
        hungerSamples += res.alive;
        starvationDeaths += res.deaths[static_cast<int>(Survivor::DeathCause::Starvation)];
        dehydrationDeaths += res.deaths[static_cast<int>(Survivor::DeathCause::Dehydration)];
        zombieDeaths += res.deaths[static_cast<int>(Survivor::DeathCause::Zombie)];
        infectionDeaths += res.deaths[static_cast<int>(Survivor::DeathCause::Infection)];
        foodCollected += res.foodCollected;
        foodEaten += res.foodEaten;
        waterCollected += res.waterCollected;
        waterDrunk += res.waterDrunk;
        waterProduced += res.waterProduced;
    }
    std::printf("average survivors: %.1f, mean hunger/thirst %.3f/%.3f, food/water reserve %.1f/%.1f days, avg deaths (starvation/dehydration/zombie/infection): %.2f/%.2f/%.2f/%.2f, food collected/eaten %.1f/%.1f, water collected/drunk/produced %.1f/%.1f/%.1f liters\n",
                (double)total / runs, hungerSamples ? hungerTotal / hungerSamples : 0.0,
                hungerSamples ? thirstTotal / hungerSamples : 0.0,
                hungerSamples ? reserveTotal / hungerSamples : 0.0,
                hungerSamples ? hydrationReserveTotal / hungerSamples : 0.0,
                (double)starvationDeaths / runs, (double)dehydrationDeaths / runs,
                (double)zombieDeaths / runs, (double)infectionDeaths / runs,
                (double)foodCollected / runs, (double)foodEaten / runs,
                (double)waterCollected / runs, (double)waterDrunk / runs,
                (double)waterProduced / runs);
    return 0;
}
