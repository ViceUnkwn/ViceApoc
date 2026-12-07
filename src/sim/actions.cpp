#include "sim/actions.h"
#include "sim/shelter.h"

namespace {
float planarDistanceSquared(Vec a, Vec b) {
    const float dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

struct RoadProjection {
    int segment = -1;
    float t = 0.f;
    Vec pos;
    float distance2 = std::numeric_limits<float>::max();
};

RoadProjection projectToRoadSegment(Vec pos, const Road& road) {
    const float dx = road.b.x - road.a.x, dy = road.b.y - road.a.y;
    const float length2 = dx * dx + dy * dy;
    const float t = length2 > 1.f
        ? std::clamp(((pos.x - road.a.x) * dx + (pos.y - road.a.y) * dy) / length2, 0.f, 1.f)
        : 0.f;
    const Vec projected{road.a.x + t * dx, road.a.y + t * dy,
                        road.a.z + t * (road.b.z - road.a.z)};
    return {static_cast<int>(road.id), t, projected, dist2XY(pos, projected)};
}

RoadProjection nearestRoadProjection(World& w, Vec pos, int preferredSegment) {
    if (preferredSegment >= 0 && preferredSegment < static_cast<int>(w.roads.size())) {
        RoadProjection preferred = projectToRoadSegment(pos, w.roads[preferredSegment]);
        // Reuse the previous edge while traveling nearby; scan the network
        // again after an off-road action has taken the person elsewhere.
        if (preferred.distance2 <= 500.f * 500.f) return preferred;
    }
    RoadProjection nearest;
    std::vector<std::uint32_t> candidates;
    candidates.reserve(64);
    const int maxRing = static_cast<int>(std::ceil(std::max(WORLD_WIDTH_M, WORLD_HEIGHT_M) /
                                                   w.roadGrid.cellSize)) + 1;
    for (int ring = 0; ring <= maxRing; ++ring) {
        candidates.clear();
        w.roadGrid.appendRing(pos, ring, candidates);
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
        for (const std::uint32_t roadId : candidates) {
            if (roadId >= w.roads.size()) continue;
            ++w.roadTravelProjectionTests;
            const RoadProjection candidate = projectToRoadSegment(pos, w.roads[roadId]);
            if (candidate.distance2 < nearest.distance2) nearest = candidate;
        }
        const float outsideDistance = w.roadGrid.distanceToOutside(pos, ring);
        if (nearest.segment >= 0 && nearest.distance2 <= outsideDistance * outsideDistance)
            return nearest;
        if (outsideDistance <= 0.f) break;
    }

    // Keep exact behavior if a future map segment lies beyond the configured
    // world extent or the spatial index has not been built.
    if (!w.roads.empty()) ++w.roadTravelFullScans;
    for (const Road& road : w.roads) {
        ++w.roadTravelProjectionTests;
        const RoadProjection candidate = projectToRoadSegment(pos, road);
        if (candidate.distance2 < nearest.distance2) nearest = candidate;
    }
    return nearest;
}

bool moveToSiteByRoads(World& w, Vec& pos, int& roadHint, int targetSite, float distanceBudget) {
    if (targetSite < 0 || targetSite >= static_cast<int>(w.loot.size()) || distanceBudget <= 0.f)
        return false;
    const Loot& target = w.loot[targetSite];
    const bool routingReady = w.roadRouteNodeCount > 0 &&
        w.roadRouteDistance.size() == w.roadRouteNodeCount * w.roadRouteNodeCount &&
        w.roadNextNode.size() == w.roadRouteDistance.size() &&
        w.roadNextSegment.size() == w.roadRouteDistance.size() &&
        target.roadAccessSegmentId >= 0 && target.roadAccessSegmentId < static_cast<int>(w.roads.size());
    if (!routingReady) {
        ++w.roadRouteFallbacks;
        moveToward(pos, target.entrancePos, distanceBudget);
        return true;
    }

    const RoadProjection source = nearestRoadProjection(w, pos, roadHint);
    if (source.segment < 0 || source.segment >= static_cast<int>(w.roads.size())) {
        ++w.roadRouteFallbacks;
        moveToward(pos, target.entrancePos, distanceBudget);
        return true;
    }
    const Road& sourceRoad = w.roads[source.segment];
    const Road& targetRoad = w.roads[target.roadAccessSegmentId];
    const Vec targetProjection = target.roadAccessPos;
    const Vec targetDoor{target.entrancePos.x, target.entrancePos.y, targetRoad.a.z};
    const std::size_t n = w.roadRouteNodeCount;
    const float sourceAccess = std::sqrt(source.distance2);
    const float targetAccess = std::sqrt(dist2XY(targetProjection, targetDoor));
    const bool sameSegment = source.segment == static_cast<int>(targetRoad.id);

    int sourceEndpoint = -1, targetEndpoint = -1;
    float bestCost = std::numeric_limits<float>::infinity();
    bool directOnSameSegment = false;
    if (sameSegment) {
        bestCost = sourceAccess + std::sqrt(dist2XY(source.pos, targetProjection)) + targetAccess;
        directOnSameSegment = true;
    } else {
        const std::uint32_t sourceNodes[2] = {sourceRoad.nodeA, sourceRoad.nodeB};
        const std::uint32_t targetNodes[2] = {targetRoad.nodeA, targetRoad.nodeB};
        const Vec sourceEnds[2] = {sourceRoad.a, sourceRoad.b};
        const Vec targetEnds[2] = {targetRoad.a, targetRoad.b};
        for (int a = 0; a < 2; ++a) for (int b = 0; b < 2; ++b) {
            const std::size_t routeCell = static_cast<std::size_t>(sourceNodes[a]) * n + targetNodes[b];
            const float networkCost = w.roadRouteDistance[routeCell];
            if (!std::isfinite(networkCost)) continue;
            const float candidate = sourceAccess + std::sqrt(dist2XY(source.pos, sourceEnds[a])) +
                networkCost + std::sqrt(dist2XY(targetEnds[b], targetProjection)) + targetAccess;
            if (candidate < bestCost) {
                bestCost = candidate;
                sourceEndpoint = a;
                targetEndpoint = b;
            }
        }
    }
    if (!std::isfinite(bestCost)) {
        ++w.roadRouteFallbacks;
        moveToward(pos, targetDoor, distanceBudget);
        return true;
    }

    // Someone already walking the short leg from the road to the door keeps
    // going. Without this each call snaps them back to the road first, which
    // is away from the door, so small movement steps (fleeing, a few seconds
    // at a time) never arrive; only long commute steps masked it.
    if (directOnSameSegment && sourceAccess > .5f) {
        const float doorFromPos = std::sqrt(dist2XY(pos, targetDoor));
        const float doorFromRoad = std::sqrt(dist2XY(targetProjection, targetDoor));
        if (doorFromPos < doorFromRoad - .5f && sourceAccess <= doorFromRoad + 1.f) {
            ++w.roadRouteCalls;
            w.roadAccessDistanceM += std::min(distanceBudget, doorFromPos);
            moveToward(pos, targetDoor, distanceBudget);
            return true;
        }
    }

    ++w.roadRouteCalls;
    float remaining = distanceBudget;
    auto movePart = [&](Vec destination, double& distanceCounter) {
        const float length = std::sqrt(dist2(pos, destination));
        if (length <= 1e-4f) { pos = destination; return false; }
        const float used = std::min(remaining, length);
        if (used >= length) pos = destination;
        else {
            const float scale = used / length;
            pos.x += (destination.x - pos.x) * scale;
            pos.y += (destination.y - pos.y) * scale;
            pos.z += (destination.z - pos.z) * scale;
        }
        remaining -= used;
        distanceCounter += used;
        return used + 1e-4f < length;
    };

    roadHint = source.segment;
    if (movePart(source.pos, w.roadAccessDistanceM)) return true;
    if (directOnSameSegment) {
        if (movePart(targetProjection, w.roadTravelDistanceM)) return true;
        roadHint = targetRoad.id;
        movePart(targetDoor, w.roadAccessDistanceM);
        return true;
    }

    const Vec sourceNodePos = w.roadNodes[sourceEndpoint == 0 ? sourceRoad.nodeA : sourceRoad.nodeB].pos;
    if (movePart(sourceNodePos, w.roadTravelDistanceM)) return true;
    std::uint32_t currentNode = sourceEndpoint == 0 ? sourceRoad.nodeA : sourceRoad.nodeB;
    const std::uint32_t destinationNode = targetEndpoint == 0 ? targetRoad.nodeA : targetRoad.nodeB;
    std::size_t guard = 0;
    while (currentNode != destinationNode && guard++ < n) {
        const std::size_t routeCell = static_cast<std::size_t>(currentNode) * n + destinationNode;
        const std::uint16_t segmentId = w.roadNextSegment[routeCell];
        const std::uint16_t nextNode = w.roadNextNode[routeCell];
        if (segmentId == std::numeric_limits<std::uint16_t>::max() ||
            segmentId >= w.roads.size() || nextNode >= n) {
            ++w.roadRouteFallbacks;
            moveToward(pos, targetDoor, remaining);
            return true;
        }
        const Road& road = w.roads[segmentId];
        const Vec nextPos = road.nodeA == currentNode ? road.b : road.a;
        roadHint = segmentId;
        if (movePart(nextPos, w.roadTravelDistanceM)) return true;
        currentNode = nextNode;
    }
    const Vec targetRoadEndpoint = targetEndpoint == 0 ? targetRoad.a : targetRoad.b;
    if (movePart(targetRoadEndpoint, w.roadTravelDistanceM)) return true;
    roadHint = targetRoad.id;
    movePart(targetProjection, w.roadTravelDistanceM);
    if (remaining > 0.f) movePart(targetDoor, w.roadAccessDistanceM);
    return true;
}

// Buildings are currently abstract interior nodes with one entrance. The
// hospital has multiple floors and one stair core; other sites are single
// floor. Returns true while the agent is travelling through a building.
bool routeBuilding(World& w, Vec& pos, int& buildingSite, std::uint8_t& floor,
                   int targetBuilding, std::uint8_t targetFloor, float speed, float dt,
                   int* roadHint = nullptr, bool useRoads = false,
                   const Zombie* breacher = nullptr) {
    const float moveSpeed = std::max(0.1f, speed);
    const float verticalSpeed = std::min(0.30f, moveSpeed);

    if (buildingSite >= static_cast<int>(w.loot.size())) buildingSite = -1;
    if (targetBuilding >= static_cast<int>(w.loot.size()) || targetBuilding < -1)
        targetBuilding = -1;

    if (buildingSite >= 0 && buildingSite != targetBuilding) {
        Loot& current = w.loot[buildingSite];
        if (roadHint && current.roadAccessSegmentId >= 0)
            *roadHint = current.roadAccessSegmentId;
        const float floorZ = current.pos.z + static_cast<float>(floor) * FLOOR_HEIGHT_M;
        Vec stairs{current.stairwellPos.x, current.stairwellPos.y, floorZ};
        if (floor > 0 && planarDistanceSquared(pos, stairs) > 2.25f) {
            moveToward(pos, stairs, moveSpeed * dt);
            return true;
        }
        if (floor > 0 || std::abs(pos.z - current.pos.z) > 0.15f) {
            const std::uint8_t previousFloor = floor;
            Vec landing{stairs.x, stairs.y, current.pos.z};
            moveToward(pos, landing, verticalSpeed * dt);
            floor = static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround((pos.z - current.pos.z) / FLOOR_HEIGHT_M)),
                0, static_cast<int>(current.floorCount) - 1));
            if (floor != previousFloor) w.stairFloorChanges += static_cast<std::uint64_t>(
                std::abs(static_cast<int>(floor) - static_cast<int>(previousFloor)));
            return true;
        }
        Vec door = current.entrancePos;
        door.z = current.pos.z;
        if (planarDistanceSquared(pos, door) > 2.25f) {
            moveToward(pos, door, moveSpeed * dt);
            return true;
        }
        pos = door;
        // Someone walking out has to open the door; a sealed entrance is
        // only as good as the last time it was used.
        if (!breacher && current.barricade > 0.f) {
            current.barricade *= .6f;
            ++w.shelter.barricadesOpenedByOccupants;
        }
        buildingSite = -1;
        floor = 0;
        ++w.buildingExits;
    }

    if (targetBuilding >= 0 && buildingSite != targetBuilding) {
        Loot& target = w.loot[targetBuilding];
        Vec door = target.entrancePos;
        door.z = target.pos.z;
        if (planarDistanceSquared(pos, door) > 2.25f) {
            if (useRoads && buildingSite < 0 && roadHint)
                moveToSiteByRoads(w, pos, *roadHint, targetBuilding, moveSpeed * dt);
            else
                moveToward(pos, door, moveSpeed * dt);
            return true;
        }
        if (breacher) {
            // A sealed door stops the dead until they wear it down. Heavier
            // and more frenzied zombies break it faster, and a crowd at the
            // door multiplies the damage because every member calls this.
            if (target.barricade > .02f) {
                const float strength = breacher->type == ZType::Brute ? 3.f :
                                       breacher->type == ZType::Runner ? 1.3f : 1.f;
                target.barricade = std::max(0.f, target.barricade -
                    dt * .0015f * strength * (1.f + .5f * breacher->frenzy));
                w.shelter.zombieBreakSeconds += dt;
                pos = door;
                if (target.barricade > .02f) return true;
                target.barricade = 0.f;
                ++w.shelter.barricadeBreaches;
                w.recordEvent(World::EventKind::BarricadeBreached, breacher->entity,
                              target.entity, door);
            }
        } else if (target.barricade > 0.f) {
            target.barricade *= .6f; // opening the door to let someone in
            ++w.shelter.barricadesOpenedByOccupants;
        }
        pos = door;
        buildingSite = targetBuilding;
        floor = 0;
        ++w.buildingEntries;
        return true;
    }

    if (buildingSite >= 0 && buildingSite == targetBuilding && floor != targetFloor) {
        const Loot& b = w.loot[buildingSite];
        if (floor >= b.floorCount || targetFloor >= b.floorCount) return false;
        const float floorZ = b.pos.z + static_cast<float>(floor) * FLOOR_HEIGHT_M;
        Vec stairs{b.stairwellPos.x, b.stairwellPos.y, floorZ};
        if (planarDistanceSquared(pos, stairs) > 2.25f) {
            moveToward(pos, stairs, moveSpeed * dt);
            return true;
        }
        const std::uint8_t previousFloor = floor;
        Vec landing{stairs.x, stairs.y,
                    b.pos.z + static_cast<float>(targetFloor) * FLOOR_HEIGHT_M};
        moveToward(pos, landing, verticalSpeed * dt);
        floor = static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::lround((pos.z - b.pos.z) / FLOOR_HEIGHT_M)),
            0, static_cast<int>(b.floorCount) - 1));
        if (floor != previousFloor) w.stairFloorChanges += static_cast<std::uint64_t>(
            std::abs(static_cast<int>(floor) - static_cast<int>(previousFloor)));
        return true;
    }

    return false;
}
}

void moveToward(Vec& p, Vec target, float speed) {
    float dx = target.x - p.x, dy = target.y - p.y, dz = target.z - p.z;
    float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d < 1e-4f) return;
    float s = std::min(speed, d);
    p.x += dx / d * s; p.y += dy / d * s; p.z += dz / d * s;
    p.x = std::max(0.f, std::min(WORLD_WIDTH_M, p.x));
    p.y = std::max(0.f, std::min(WORLD_HEIGHT_M, p.y));
    p.z = std::max(0.f, std::min(WORLD_MAX_ELEVATION_M, p.z));
}
void moveAway(Vec& p, Vec from, float speed) {
    moveToward(p, Vec{p.x + (p.x - from.x), p.y + (p.y - from.y), p.z + (p.z - from.z)}, speed);
}

// Integrate wandering in hourly segments so agents on coarse schedules keep
// the same kind of persistent, gently turning paths as hourly updates.
static void walk(World& w, Vec& pos, float& heading, float speed, float elapsedSeconds,
                 std::uint64_t entityId, std::uint64_t randomStream) {
    float remaining = std::max(0.f, elapsedSeconds);
    std::uint64_t segmentStart = w.simSeconds >= static_cast<std::uint64_t>(remaining)
        ? w.simSeconds - static_cast<std::uint64_t>(remaining) : 0;
    while (remaining > 0.f) {
        const std::uint64_t secondsToBoundary = SECONDS_PER_HOUR - segmentStart % SECONDS_PER_HOUR;
        const float segment = std::min(remaining, static_cast<float>(secondsToBoundary));
        if (segmentStart % SECONDS_PER_HOUR == 0) {
            const float turn = w.randomFor(entityId, segmentStart / SECONDS_PER_HOUR, randomStream);
            heading += (turn - 0.5f) * 0.7f;
        }
        pos.x += std::cos(heading) * speed * segment;
        pos.y += std::sin(heading) * speed * segment;
        if (pos.x < 0 || pos.x > WORLD_WIDTH_M || pos.y < 0 || pos.y > WORLD_HEIGHT_M)
            heading += 3.14159f;
        pos.x = std::max(0.f, std::min(WORLD_WIDTH_M, pos.x));
        pos.y = std::max(0.f, std::min(WORLD_HEIGHT_M, pos.y));
        segmentStart += static_cast<std::uint64_t>(segment);
        remaining -= segment;
    }
}

static bool resolveFoodDispute(World& w, int claimant, Loot& site) {
    Survivor& s = w.sv[claimant];
    const std::uint64_t disputeCooldown = 5 * SECONDS_PER_MINUTE;
    if (site.stock > 3 || site.lastFoodClaimant < 0 || site.lastFoodClaimant == claimant ||
        site.lastFoodClaimant >= static_cast<int>(w.sv.size()) ||
        w.simSeconds < site.lastFoodClaimSeconds || w.simSeconds - site.lastFoodClaimSeconds > 2 * SECONDS_PER_MINUTE ||
        (site.lastConflictSeconds && w.simSeconds - site.lastConflictSeconds < disputeCooldown)) return false;

    Survivor& other = w.sv[site.lastFoodClaimant];
    if (!other.alive || dist2(s.pos, other.pos) > 100.f) return false;
    const float trust = .5f * (s.trustWith(other.entity) + other.trustWith(s.entity));
    const float tension = clamp01(.08f + .24f * s.n.hunger + .16f * s.t.greed +
                                  .12f * s.n.stress + .18f * s.t.aggression -
                                  .42f * trust - .14f * s.t.empathy);
    if (w.rnd01() >= tension) return false;

    // Scarcity can damage trust even between people who already know one
    // another. Strangers become acquaintances with a poor first impression.
    const bool learnedOther = s.establishRelationship(other.entity, .08f, .35f, RelationshipAcquaintance);
    const bool learnedSelf = other.establishRelationship(s.entity, .08f, .35f, RelationshipAcquaintance);
    if (learnedOther || learnedSelf)
        w.recordEvent(World::EventKind::RelationshipFormed, s.entity, other.entity, s.pos);
    s.adjustTrust(other.entity, -.10f);
    other.adjustTrust(s.entity, -.10f);
    s.adjustResentment(other.entity, .14f);
    other.adjustResentment(s.entity, .14f);
    s.adjustFear(other.entity, .03f);
    other.adjustFear(s.entity, .03f);
    s.n.stress = clamp01(s.n.stress + .14f);
    other.n.stress = clamp01(other.n.stress + .10f);
    ++s.conflictCount;
    ++other.conflictCount;
    s.lastConflictSeconds = other.lastConflictSeconds = w.simSeconds;
    site.lastConflictSeconds = w.simSeconds;
    ++w.resourceConflicts;
    w.recordEvent(World::EventKind::ResourceConflict, s.entity, other.entity, s.pos,
                  static_cast<float>(site.id));
    return true;
}

static void emitSurvivorNoise(World& w, Survivor& s, float loud) {
    constexpr std::uint64_t interval = 10 * SIM_SECONDS_PER_TICK;
    if (s.lastNoiseSeconds != 0 && w.simSeconds < s.lastNoiseSeconds + interval) return;
    s.lastNoiseSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
    w.emit(s.pos, loud, false, s.buildingSite, s.floor);
}

static void emitZombieGroan(World& w, Zombie& z) {
    constexpr std::uint64_t interval = 15 * SIM_SECONDS_PER_TICK;
    if (z.lastGroanSeconds != 0 && w.simSeconds < z.lastGroanSeconds + interval) return;
    z.lastGroanSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
    w.emit(z.pos, 0.5f, true, z.buildingSite, z.floor);
}

// ---------------- SURVIVOR ACTIONS ----------------
// Anyone heading out on an errand from their own home packs water and a meal,
// the same way workers do before a shift. Without this, residents who are not
// on a shift leave with nothing in hand and can die of thirst away from home
// while their own tap and pantry are stocked.
static void packHomeSuppliesForTrip(World& w, Survivor& s) {
    if (s.inpatient || s.homeSite < 0 || s.homeSite >= static_cast<int>(w.loot.size())) return;
    Loot& home = w.loot[s.homeSite];
    if (dist2(s.pos, home.pos) > 3600.f) return;
    if (s.food == 0 && home.stock > 0) {
        --home.stock;
        ++s.food;
    }
    const int packed = std::min({3 - s.water, home.waterStock, 3});
    if (packed > 0) {
        home.waterStock -= packed;
        s.water += packed;
        w.waterCollected += static_cast<std::uint64_t>(packed);
        w.recordEvent(World::EventKind::WaterCollected, s.entity, home.entity, s.pos,
                      static_cast<float>(packed));
    }
}

ActionOutcome act(World& w, int i, const Percept& p, float elapsedSeconds) {
    Survivor& s = w.sv[i];
    const float dt = std::max(1.f, elapsedSeconds);
    if (s.cur == Action::Scavenge || s.cur == Action::Explore) packHomeSuppliesForTrip(w, s);
    switch (s.cur) {
    case Action::Flee: {
        const std::uint64_t now = w.simSeconds;
        const int siteCount = static_cast<int>(w.loot.size());
        // Keep the chosen refuge only while it is still reachable, still open
        // to this person, and the dead are not already at its door.
        if (s.shelterSite >= 0) {
            bool keep = s.shelterSite < siteCount && survivorMayShelterAt(w, s, s.shelterSite);
            if (keep && s.buildingSite != s.shelterSite) {
                if (now >= s.shelterSeekUntilSeconds) { keep = false; ++w.shelter.abandoned; }
                else if (p.hasThreatPos) {
                    const Loot& refuge = w.loot[s.shelterSite];
                    if (dist2XY(p.threatPos, refuge.entrancePos) < 20.f * 20.f) {
                        keep = false; ++w.shelter.compromised;
                    }
                }
            }
            if (!keep) s.shelterSite = -1;
        }
        // Picking a destination is the point of fleeing: pick once and commit,
        // and do not rescan every few seconds when nothing is in reach.
        if (s.shelterSite < 0 && p.hasThreatPos && now >= s.shelterRetryAfterSeconds) {
            const int site = chooseShelterSite(w, s, p);
            if (site >= 0) {
                s.shelterSite = site;
                s.shelterSeekUntilSeconds = now + 15 * SECONDS_PER_MINUTE;
                const Loot& refuge = w.loot[site];
                ++w.shelter.sought;
                ++w.shelter.soughtByType[static_cast<std::size_t>(refuge.type)];
                w.recordEvent(World::EventKind::ShelterSought, s.entity, refuge.entity, s.pos,
                              std::sqrt(dist2XY(s.pos, refuge.entrancePos)));
            } else {
                ++w.shelter.noDestination;
                s.shelterRetryAfterSeconds = now + 30;
            }
        }
        if (s.shelterSite >= 0) {
            auto arrived = [&]() {
                if (s.buildingSite != s.shelterSite) return false;
                if (now >= s.shelterStayUntilSeconds) {
                    const Loot& refuge = w.loot[s.shelterSite];
                    ++w.shelter.reached;
                    ++w.shelter.reachedByType[static_cast<std::size_t>(refuge.type)];
                    w.recordEvent(World::EventKind::ShelterReached, s.entity, refuge.entity, s.pos);
                }
                beginSheltering(w, s, s.shelterSite);
                return true;
            };
            if (arrived()) return ActionOutcome::Progress;
            const bool moving = routeBuilding(w, s.pos, s.buildingSite, s.floor, s.shelterSite, 0,
                                              s.speed() * 1.25f, dt, &s.roadSegmentHint, true);
            if (s.buildingSite < 0 && s.inpatient) {
                s.inpatient = false;
                s.hospitalRoom = -1;
            }
            if (s.buildingSite < 0) emitSurvivorNoise(w, s, 0.45f);
            if (arrived() || moving) return ActionOutcome::Progress;
            s.shelterSite = -1; // could not path there; fall back to open-ground flight
        }
        if (p.hasThreatPos) {
            if (s.buildingSite >= 0 && routeBuilding(w, s.pos, s.buildingSite, s.floor,
                                                     -1, 0, s.speed() * 1.25f, dt))
                return ActionOutcome::Progress;
            if (s.buildingSite < 0 && s.inpatient) {
                s.inpatient = false;
                s.hospitalRoom = -1;
            }
            moveAway(s.pos, p.threatPos, s.speed() * 1.25f * dt);
            emitSurvivorNoise(w, s, 0.45f);
            return ActionOutcome::Progress;
        }
        return ActionOutcome::NoTarget; }
    case Action::Fight:
        if (p.zIdx < 0 || p.zIdx >= static_cast<int>(w.zb.size())) {
            ++w.combat.survivorFightNoTarget;
            return ActionOutcome::NoTarget;
        }
        {
            Zombie& z = w.zb[p.zIdx];
            if (!z.alive) {
                ++w.combat.survivorFightDeadTarget;
                return ActionOutcome::NoTarget;
            }
            const float distance = std::sqrt(dist2(s.pos, z.pos));
            const bool sameSpace = (s.buildingSite < 0 && z.buildingSite < 0) ||
                (s.buildingSite >= 0 && s.buildingSite == z.buildingSite && s.floor == z.floor);
            float firearmRange = 0.f, firearmDamage = 0.f, firearmNoise = 0.f;
            switch (s.weapon) {
            case WeaponKind::Handgun: firearmRange = 30.f; firearmDamage = .46f; firearmNoise = 3.8f; break;
            case WeaponKind::Shotgun: firearmRange = 18.f; firearmDamage = .82f; firearmNoise = 4.8f; break;
            case WeaponKind::Rifle: firearmRange = 55.f; firearmDamage = .68f; firearmNoise = 4.4f; break;
            default: break;
            }
            // Armed survivors keep shooting when a zombie closes to melee range
            // (with a grappling penalty) instead of dropping to bare-hand blows.
            if (sameSpace && firearmRange > 0.f && s.ammunition > 0 &&
                distance <= firearmRange) {
                constexpr std::uint64_t shotCooldown = 2 * SIM_SECONDS_PER_TICK;
                if (s.lastShotSeconds != 0 && w.simSeconds < s.lastShotSeconds + shotCooldown)
                    return ActionOutcome::NoEffect;
                --s.ammunition;
                s.lastShotSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
                ++w.combat.survivorShotsFired;
                const float training = s.skills[static_cast<int>(Skill::Security)];
                const float awareness = s.skills[static_cast<int>(Skill::Awareness)];
                const float distanceFactor = 1.f - .35f * distance / firearmRange;
                const float closeQuartersMul = distance <= 1.8f ? .85f : 1.f;
                const float hitChance = std::clamp((.30f + .38f * training + .12f * awareness) *
                                                   distanceFactor * closeQuartersMul, .12f, .78f);
                if (w.rnd01() < hitChance) {
                    z.hp -= firearmDamage;
                    w.combat.survivorFirearmDamage += firearmDamage;
                    ++w.combat.survivorShotsHit;
                    if (z.hp <= 0.f && z.alive) {
                        z.alive = false;
                        w.zombieGrid.update(p.zIdx, z.pos, false);
                        ++w.kills;
                        ++w.combat.survivorFirearmKills;
                        s.n.morale = clamp01(s.n.morale + 0.03f);
                    }
                } else {
                    ++w.combat.survivorShotsMissed;
                }
                // Gunshots bypass the ordinary footstep/groan rate limit:
                // every shot is a world sound event that can draw nearby dead.
                s.lastNoiseSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
                w.emit(s.pos, firearmNoise, false, s.buildingSite, s.floor);
                return ActionOutcome::Progress;
            }
            const bool needsBuildingRoute = s.buildingSite != z.buildingSite ||
                (s.buildingSite >= 0 && s.buildingSite == z.buildingSite && s.floor != z.floor);
            const bool needsStairs = s.buildingSite >= 0 && s.buildingSite == z.buildingSite &&
                                     s.floor != z.floor;
            if (needsBuildingRoute &&
                routeBuilding(w, s.pos, s.buildingSite, s.floor, z.buildingSite, z.floor,
                              s.speed() * 0.7f, dt)) {
                ++w.combat.survivorFightMoveSteps;
                if (needsStairs) ++w.combat.survivorFightStairSteps;
                return ActionOutcome::Progress;
            }
            if (std::sqrt(dist2(s.pos, z.pos)) > 1.8f) {
                moveToward(s.pos, z.pos, s.speed() * 0.7f * dt);
                ++w.combat.survivorFightMoveSteps;
                emitSurvivorNoise(w, s, 0.9f);
                return ActionOutcome::Progress;
            }
            ++w.combat.survivorMeleeAttempts;
            const float securitySkill = s.skills[static_cast<int>(Skill::Security)];
            float meleeHitMul = 1.f;
            float meleeDamage = 0.02f + 0.03f * s.t.aggression + 0.03f * securitySkill;
            switch (s.weapon) {
            case WeaponKind::Knife: meleeHitMul = 1.5f; meleeDamage = .22f + .10f * securitySkill; break;
            case WeaponKind::Bat:   meleeHitMul = 1.3f; meleeDamage = .38f + .10f * securitySkill; break;
            case WeaponKind::Axe:   meleeHitMul = 1.2f; meleeDamage = .60f + .12f * securitySkill; break;
            // An empty or jammed gun is still a club: better than fists, far worse than a real melee weapon.
            case WeaponKind::Handgun: meleeDamage = .08f + .04f * securitySkill; break;
            case WeaponKind::Shotgun: case WeaponKind::Rifle: meleeDamage = .12f + .05f * securitySkill; break;
            default: break;
            }
            const float hitChancePerSecond = std::min(.90f, (0.06f + 0.12f * s.t.aggression +
                0.10f * securitySkill) * meleeHitMul);
            if (w.rnd01() < 1.f - std::pow(1.f - hitChancePerSecond, dt)) {
                // Bare-handed attacks are intentionally much weaker than
                // firearms and make close combat a costly last resort.
                const float damage = meleeDamage;
                z.hp -= damage;
                w.combat.survivorMeleeDamage += damage;
                ++w.survivorZombieHits;
                ++w.combat.survivorMeleeHits;
                if (z.hp <= 0.f && z.alive) {
                    z.alive = false;
                    w.zombieGrid.update(p.zIdx, z.pos, false);
                    ++w.kills;
                    ++w.combat.survivorMeleeKills;
                    s.n.morale = clamp01(s.n.morale + 0.03f);
                }
                if (isMelee(s.weapon) && (s.weaponDurability -= 1.f) <= 0.f) {
                    // The weapon snaps or is too battered to use; back to bare hands
                    // until the person scavenges a replacement.
                    s.weapon = WeaponKind::None;
                    s.weaponDurability = 0.f;
                    ++w.meleeWeaponsBroken;
                }
                emitSurvivorNoise(w, s, 0.9f);
                return ActionOutcome::Progress;
            }
            ++w.combat.survivorMeleeMisses;
            emitSurvivorNoise(w, s, 0.9f);
            return ActionOutcome::NoEffect;
        }
    case Action::Hide:
        if (p.threat <= 0.f) return ActionOutcome::NoTarget;
        s.n.stress = std::max(0.f, s.n.stress - 0.01f); // quiet and still
        // Hiding indoors is sheltering: stay put instead of wandering out later.
        if (s.buildingSite >= 0 && s.buildingSite < static_cast<int>(w.loot.size()) &&
            isShelterSite(w.loot[s.buildingSite].type))
            beginSheltering(w, s, s.buildingSite);
        return ActionOutcome::Progress;
    case Action::Barricade: {
        if (s.buildingSite < 0 || s.buildingSite >= static_cast<int>(w.loot.size()))
            return ActionOutcome::NoTarget;
        Loot& b = w.loot[s.buildingSite];
        if (!canBarricade(b.type)) return ActionOutcome::NoTarget;
        // Sealing a door with the dead already inside is pointless.
        if (p.zIdx >= 0 && p.zIdx < static_cast<int>(w.zb.size()) && w.zb[p.zIdx].alive &&
            w.zb[p.zIdx].buildingSite == s.buildingSite)
            return ActionOutcome::NoEffect;
        const float skill = s.skills[static_cast<int>(Skill::Construction)];
        const float cap = barricadeCap(b, skill);
        const float before = b.barricade;
        // One capable person seals a door in about twenty minutes; several
        // people working together add up because each calls this in turn.
        // The first stretch (lock the door, shove furniture against it) goes
        // quickly; reinforcing it takes longer.
        const float rate = (.5f + .5f * skill + .25f * s.t.fitness) / 1200.f *
                           (before < .30f ? 4.f : 1.f);
        b.barricade = std::min(cap, before + rate * dt);
        ++w.shelter.barricadeActions;
        w.shelter.barricadeBuildSeconds += dt;
        if (before < .5f && b.barricade >= .5f) {
            ++w.shelter.barricadesRaised;
            w.recordEvent(World::EventKind::BarricadeRaised, s.entity, b.entity, s.pos, b.barricade);
        }
        beginSheltering(w, s, s.buildingSite);
        emitSurvivorNoise(w, s, 0.25f); // dragging furniture is not silent
        return ActionOutcome::Progress; }
    case Action::Eat:
        if (w.simSeconds - s.lastMealSeconds < MIN_MEAL_INTERVAL_SECONDS)
            return ActionOutcome::NoEffect;
        if (w.simSeconds - s.lastMealSeconds >= MIN_MEAL_INTERVAL_SECONDS) {
            int* stock = nullptr;
            enum class MealSource { Carry, Home, PublicSite } source = MealSource::Carry;
            if (s.food > 0) stock = &s.food;
            else if (s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
                     dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f && w.loot[s.homeSite].stock > 0) {
                stock = &w.loot[s.homeSite].stock;
                source = MealSource::Home;
            }
            else if (!s.crisisEvacuating && s.workSite >= 0 &&
                     s.workSite < static_cast<int>(w.loot.size()) &&
                     (s.lifeStatus == LifeStatus::Employed || s.lifeStatus == LifeStatus::Student) &&
                     (s.nightShift ? (w.hourOfDay() >= s.shiftStartHour || w.hourOfDay() < s.shiftEndHour)
                                   : (w.hourOfDay() >= s.shiftStartHour && w.hourOfDay() < s.shiftEndHour)) &&
                     dist2XY(s.pos, w.loot[s.workSite].pos) <= 2500.f &&
                     w.loot[s.workSite].stock > 0) {
                stock = &w.loot[s.workSite].stock;
                source = MealSource::PublicSite;
            }
            else if (p.foodIdx >= 0 && p.foodIdx < static_cast<int>(w.loot.size()) &&
                     dist2(s.pos, w.loot[p.foodIdx].pos) < 2500.f && w.loot[p.foodIdx].stock > 0) {
                stock = &w.loot[p.foodIdx].stock;
                source = MealSource::PublicSite;
            }
            if (stock) {
                (*stock)--;
                w.foodEaten++;
                s.lastMealSeconds = w.simSeconds;
                s.n.hunger = std::max(0.f, s.n.hunger - HUNGER_RELIEF_PER_MEAL);
                s.nutritionReserveDays = std::min(BODY_RESERVE_MAX_DAYS,
                                                  s.nutritionReserveDays + 1.f / MEALS_PER_RATION_DAY);
                if (source == MealSource::Carry) ++w.foodEatenFromCarry;
                else if (source == MealSource::Home) ++w.foodEatenAtHome;
                else ++w.foodEatenAtPublicSite;
                return ActionOutcome::Progress;
            }
        }
        return ActionOutcome::NoResource;
    case Action::Drink: {
        if (w.simSeconds - s.lastDrinkSeconds < MIN_DRINK_INTERVAL_SECONDS)
            return ActionOutcome::NoEffect;
        int* sourceStock = nullptr;
        bool carried = false;
        bool homeSource = false;
        EntityId sourceEntity{};
        if (s.water > 0) {
            --s.water;
            carried = true;
        } else if (s.buildingSite >= 0 && s.buildingSite < static_cast<int>(w.loot.size()) &&
                   w.loot[s.buildingSite].waterStock > 0) {
            sourceStock = &w.loot[s.buildingSite].waterStock;
            sourceEntity = w.loot[s.buildingSite].entity;
            homeSource = s.buildingSite == s.homeSite;
        } else if (!s.crisisEvacuating && s.workSite >= 0 &&
                   s.workSite < static_cast<int>(w.loot.size()) &&
                   (s.lifeStatus == LifeStatus::Employed || s.lifeStatus == LifeStatus::Student) &&
                   (s.nightShift ? (w.hourOfDay() >= s.shiftStartHour || w.hourOfDay() < s.shiftEndHour)
                                 : (w.hourOfDay() >= s.shiftStartHour && w.hourOfDay() < s.shiftEndHour)) &&
                   dist2XY(s.pos, w.loot[s.workSite].pos) <= 2500.f &&
                   w.loot[s.workSite].waterStock > 0) {
            sourceStock = &w.loot[s.workSite].waterStock;
            sourceEntity = w.loot[s.workSite].entity;
            homeSource = s.workSite == s.homeSite;
        } else if (s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
                   dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f &&
                   w.loot[s.homeSite].waterStock > 0) {
            sourceStock = &w.loot[s.homeSite].waterStock;
            sourceEntity = w.loot[s.homeSite].entity;
            homeSource = true;
        }
        if (sourceStock) --(*sourceStock);
        if (!carried && !sourceStock) return ActionOutcome::NoResource;

        s.lastDrinkSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
        s.n.thirst = std::max(0.f, s.n.thirst - THIRST_RELIEF_PER_LITER);
        s.hydrationReserveDays = std::min(WATER_RESERVE_MAX_DAYS,
            s.hydrationReserveDays + 1.f / WATER_UNITS_PER_DAY);
        ++w.waterDrunk;
        if (carried) ++w.waterDrunkFromCarry;
        else if (homeSource) ++w.waterDrunkAtHome;
        else ++w.waterDrunkAtSite;
        w.recordEvent(World::EventKind::WaterDrunk, s.entity, sourceEntity, s.pos, 1.f);
        return ActionOutcome::Progress;
    }
    case Action::Rest:
        if (s.n.fatigue <= 0.001f) return ActionOutcome::NoEffect;
        s.n.fatigue = std::max(0.f, s.n.fatigue - dt /
                               static_cast<float>(FATIGUE_REST_SECONDS_TO_EMPTY));
        return ActionOutcome::Progress;
    case Action::Scavenge: {
        const bool householdFoodAccessible = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
            w.loot[s.homeSite].stock > 0 && dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f;
        const bool householdWaterAccessible = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
            w.loot[s.homeSite].waterStock > 0 && dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f;
        const int homeStock = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size())
            ? w.loot[s.homeSite].stock : 0;
        int householdSize = 1;
        if (s.householdId >= 0 && s.householdId < static_cast<int>(w.households.size()))
            householdSize = std::max(1, static_cast<int>(w.households[s.householdId].members.size()));
        const int restockThreshold = std::max(6, householdSize * 3);
        // Critical dehydration: go home to the tap. Arriving inside the 60 m
        // access radius lets the Drink action fire.
        if (s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
            !householdWaterAccessible && p.waterIdx == s.homeSite &&
            w.loot[s.homeSite].waterStock > 0 && s.water < 1 && s.hydrationReserveDays < 2.f) {
            const Loot& home = w.loot[s.homeSite];
            // Within about 1.5 km, a person dying of thirst cuts across country
            // rather than following a road network that may detour for km.
            const bool crossCountry = s.buildingSite < 0 && dist2(s.pos, home.pos) < 1500.f * 1500.f;
            if (!crossCountry &&
                routeBuilding(w, s.pos, s.buildingSite, s.floor, s.homeSite, 0,
                              s.speed(), dt, &s.roadSegmentHint, true))
                return ActionOutcome::Progress;
            moveToward(s.pos, home.pos, s.speed() * dt);
            return ActionOutcome::Progress;
        }
        const bool foodTrip = !householdFoodAccessible &&
            ((s.foodTargetSite >= 0 && p.foodIdx == s.foodTargetSite) ||
            (s.food == 0 && (s.n.hunger >= .60f ||
                             homeStock <= restockThreshold))) &&
            p.foodIdx >= 0 && p.foodIdx != s.homeSite;
        const bool urgentWater = s.water < 6 && !householdWaterAccessible && p.waterIdx >= 0 &&
            (s.waterTargetSite == p.waterIdx || s.hydrationReserveDays < WATER_RESERVE_MIN_DAYS + 1.f ||
             s.n.thirst > .65f);
        const bool farmInputTrip = s.farmInputTargetSite >= 0 &&
            p.lootIdx == s.farmInputTargetSite &&
            s.farmInputTargetSite < static_cast<int>(w.loot.size()) &&
            farmSupplierForWorker(w, s, w.loot[s.farmInputTargetSite]);
        const int targetSite = urgentWater ? p.waterIdx :
            (foodTrip ? p.foodIdx : p.lootIdx);
        if (targetSite >= 0 && targetSite < static_cast<int>(w.loot.size()) &&
            targetSite != s.homeSite) {
            Loot& l = w.loot[targetSite];
            if (routeBuilding(w, s.pos, s.buildingSite, s.floor, targetSite, 0,
                              s.speed() * 0.9f, dt, &s.roadSegmentHint, true))
                return ActionOutcome::Progress;
            const float oldDistance = dist2(s.pos, l.pos);
            moveToward(s.pos, l.pos, s.speed() * 0.9f * dt);
            if (!urgentWater && dist2(s.pos, l.pos) < 4.f && l.stock > 0 && s.food < 6 &&
                w.rnd01() < 1.f - std::pow(.75f, dt)) {
                if (resolveFoodDispute(w, i, l)) {
                    // The challenged survivor must look elsewhere or return
                    // after the dispute cools down; this ration remains on-site.
                } else {
                    --l.stock;
                    ++s.food;
                    ++w.foodCollected;
                    l.lastFoodClaimant = i;
                    l.lastFoodClaimSeconds = w.simSeconds;
                    emitSurvivorNoise(w, s, 0.2f);
                    return ActionOutcome::Progress;
                }
            }
            else if (urgentWater && dist2(s.pos, l.pos) < 4.f && l.waterStock > 0 && s.water < 6) {
                const int collected = std::min({3, 6 - s.water, l.waterStock});
                l.waterStock -= collected;
                s.water += collected;
                w.waterCollected += static_cast<std::uint64_t>(collected);
                w.recordEvent(World::EventKind::WaterCollected, s.entity, l.entity, s.pos,
                              static_cast<float>(collected));
                emitSurvivorNoise(w, s, 0.2f);
                return ActionOutcome::Progress;
            }
            else if (farmInputTrip && dist2(s.pos, l.pos) < 4.f) {
                if (needsFarmSeedRestock(w, s) &&
                    l.type == SiteType::FarmSupply && l.seedStock > 0) {
                    const int collected = std::min(FARM_SEED_CARRY_CAP - s.seedItems,
                                                   l.seedStock);
                    if (collected > 0) {
                        l.seedStock -= collected;
                        s.seedItems += collected;
                        w.farmSeedsCollected += static_cast<std::uint64_t>(collected);
                        w.recordEvent(World::EventKind::SeedCollected, s.entity, l.entity, s.pos,
                                      static_cast<float>(collected));
                        emitSurvivorNoise(w, s, 0.2f);
                        return ActionOutcome::Progress;
                    }
                } else if (needsFarmFeedRestock(w, s) &&
                           l.type == SiteType::FeedStore && l.feedStock > 0) {
                    const int collected = std::min(FARM_FEED_CARRY_CAP - s.feedItems,
                                                   l.feedStock);
                    if (collected > 0) {
                        l.feedStock -= collected;
                        s.feedItems += collected;
                        w.farmFeedCollected += static_cast<std::uint64_t>(collected);
                        w.recordEvent(World::EventKind::FeedCollected, s.entity, l.entity, s.pos,
                                      static_cast<float>(collected));
                        emitSurvivorNoise(w, s, 0.2f);
                        return ActionOutcome::Progress;
                    }
                }
            }
            else if (dist2(s.pos, l.pos) < 4.f && l.weaponStock > 0 &&
                     (s.weapon == WeaponKind::None || isMelee(s.weapon)) &&
                     w.rnd01() < 1.f - std::pow(.90f, dt)) {
                --l.weaponStock;
                if (l.type == SiteType::Police || w.rnd01() < .45f) s.weapon = WeaponKind::Handgun;
                else if (w.rnd01() < .55f) s.weapon = WeaponKind::Shotgun;
                else s.weapon = WeaponKind::Rifle;
                ++w.weaponsScavenged;
                emitSurvivorNoise(w, s, 0.2f);
                return ActionOutcome::Progress;
            }
            else if (dist2(s.pos, l.pos) < 4.f && l.meleeStock > 0 && s.weapon == WeaponKind::None &&
                     w.rnd01() < 1.f - std::pow(.90f, dt)) {
                --l.meleeStock;
                const float k = w.rnd01();
                if (l.type == SiteType::GunStore) s.weapon = WeaponKind::Knife;
                else if (l.type == SiteType::Police) s.weapon = WeaponKind::Bat;
                else s.weapon = k < .40f ? WeaponKind::Axe : (k < .80f ? WeaponKind::Bat : WeaponKind::Knife);
                s.weaponDurability = meleeDurabilityFor(s.weapon);
                ++w.meleeWeaponsScavenged;
                emitSurvivorNoise(w, s, 0.2f);
                return ActionOutcome::Progress;
            }
            else if (dist2(s.pos, l.pos) < 4.f && l.ammunitionStock > 0 &&
                     isFirearm(s.weapon) && s.ammunition < 24 &&
                     w.rnd01() < 1.f - std::pow(.82f, dt)) {
                const int collected = std::min({12, 24 - s.ammunition, l.ammunitionStock});
                l.ammunitionStock -= collected;
                s.ammunition += collected;
                w.ammunitionScavenged += static_cast<std::uint64_t>(collected);
                emitSurvivorNoise(w, s, 0.2f);
                return ActionOutcome::Progress;
            }
            else if (dist2(s.pos, l.pos) < 4.f && l.medicalStock > 0 && s.medicalItems < 2 &&
                     w.rnd01() < 1.f - std::pow(1.f - (0.20f + 0.35f * s.skills[static_cast<int>(Skill::Medical)]), dt)) {
                --l.medicalStock;
                ++s.medicalItems;
                ++w.medicalItemsScavenged;
                emitSurvivorNoise(w, s, 0.2f);
                return ActionOutcome::Progress;
            }
            else if (dist2(s.pos, l.pos) < 4.f && l.toolStock > 0 && s.toolItems < 3 &&
                     w.rnd01() < 1.f - std::pow(1.f - (0.18f + 0.3f * s.skills[static_cast<int>(Skill::Mechanical)]), dt)) {
                --l.toolStock;
                ++s.toolItems;
                ++w.toolsScavenged;
                emitSurvivorNoise(w, s, 0.2f);
                return ActionOutcome::Progress;
            }
            emitSurvivorNoise(w, s, 0.2f);
            if (dist2(s.pos, l.pos) + 0.01f < oldDistance) return ActionOutcome::Progress;
            return ActionOutcome::NoResource;
        }
        emitSurvivorNoise(w, s, 0.2f);
        return ActionOutcome::NoTarget;
    }
    case Action::HelpAlly:
        if (p.hurtIdx >= 0 && p.hurtIdx < static_cast<int>(w.sv.size()) && w.sv[p.hurtIdx].alive) {
            Survivor& a = w.sv[p.hurtIdx];
            if (s.buildingSite != a.buildingSite &&
                routeBuilding(w, s.pos, s.buildingSite, s.floor, a.buildingSite, a.floor,
                              s.speed() * 0.9f, dt))
                return ActionOutcome::Progress;
            if (s.buildingSite == a.buildingSite && s.floor != a.floor &&
                routeBuilding(w, s.pos, s.buildingSite, s.floor, a.buildingSite, a.floor,
                              s.speed() * 0.9f, dt))
                return ActionOutcome::Progress;
            moveToward(s.pos, a.pos, s.speed() * 0.9f * dt);
            if (dist2(s.pos, a.pos) < 4.f) {
                // Social support can ease stress, but health recovery must be
                // tied to medical supplies and a care skill (not implemented yet).
                a.n.stress = std::max(0.f, a.n.stress - 0.002f * dt);
                const bool recentBite = a.lastBiteSeconds > 0 && w.simSeconds >= a.lastBiteSeconds &&
                    w.simSeconds - a.lastBiteSeconds < 6 * SECONDS_PER_HOUR;
                const bool visibleInfection = a.infection != Survivor::InfectionState::None &&
                    (!a.hidingWound || a.infection == Survivor::InfectionState::Symptomatic);
                bool treated = false;
                if (s.medicalItems > 0 && s.skills[static_cast<int>(Skill::Medical)] >= .25f &&
                    w.simSeconds - s.lastMedicalTreatment >= 6 * SECONDS_PER_HOUR &&
                    (a.hp < .9f || recentBite || visibleInfection)) {
                    --s.medicalItems;
                    s.lastMedicalTreatment = w.simSeconds;
                    a.hp = std::min(1.f, a.hp + .08f + .22f * s.skills[static_cast<int>(Skill::Medical)]);
                    if (a.infection == Survivor::InfectionState::Incubating)
                    {
                        const std::uint64_t extension = static_cast<std::uint64_t>(
                            2 * SECONDS_PER_HOUR * s.skills[static_cast<int>(Skill::Medical)]);
                        a.infectionSecondsRemaining += extension;
                        a.infectionSymptomThresholdSeconds += extension;
                    }
                    if (visibleInfection) a.hidingWound = false;
                    treated = true;
                }
                bool helperBondCreated = false;
                bool aidedBondCreated = false;
                Bond& helperView = s.ensureBond(a.entity, RelationshipAcquaintance, &helperBondCreated);
                Bond& aidedView = a.ensureBond(s.entity, RelationshipAcquaintance, &aidedBondCreated);
                if (helperBondCreated || aidedBondCreated)
                    w.recordEvent(World::EventKind::RelationshipFormed, s.entity, a.entity, s.pos);
                constexpr std::uint64_t aidRelationshipCooldown = 6 * SECONDS_PER_HOUR;
                if (helperView.lastAidSeconds == 0 || w.simSeconds >= helperView.lastAidSeconds + aidRelationshipCooldown) {
                    helperView.closeness = clamp01(helperView.closeness + 0.006f);
                    helperView.familiarity = clamp01(helperView.familiarity + 0.01f);
                    helperView.trust = clamp01(helperView.trust + 0.012f);
                    aidedView.closeness = clamp01(aidedView.closeness + 0.012f);
                    aidedView.familiarity = clamp01(aidedView.familiarity + 0.01f);
                    aidedView.trust = clamp01(aidedView.trust + (treated ? 0.035f : 0.02f));
                    aidedView.respect = clamp01(aidedView.respect + (treated ? 0.035f : 0.01f));
                    aidedView.obligation = clamp01(aidedView.obligation + 0.025f);
                    helperView.lastAidSeconds = aidedView.lastAidSeconds = w.simSeconds;
                    if (helperView.interactionCount < UINT32_MAX) ++helperView.interactionCount;
                    if (aidedView.interactionCount < UINT32_MAX) ++aidedView.interactionCount;
                    w.recordEvent(World::EventKind::AidGiven, s.entity, a.entity, s.pos,
                                  treated ? 1.f : 0.f);
                }
                return ActionOutcome::Progress;
            }
            return ActionOutcome::Progress;
        }
        return ActionOutcome::NoTarget;
    case Action::ShareFood: {
        if (p.shareIdx < 0 || p.shareIdx >= static_cast<int>(w.sv.size()) || s.food < 2)
            return ActionOutcome::NoTarget;
        Survivor& ally = w.sv[p.shareIdx];
        if (!ally.alive) return ActionOutcome::NoTarget;
        moveToward(s.pos, ally.pos, s.speed() * .8f * dt);
        if (dist2(s.pos, ally.pos) >= 4.f) return ActionOutcome::Progress;

        const Bond* existing = s.findBond(ally.entity);
        const bool household = s.householdId >= 0 && s.householdId == ally.householdId;
        const bool trusted = existing && existing->trust >= .65f && existing->closeness >= .25f;
        if (!household && !trusted) return ActionOutcome::NoTarget;
        const bool recipientNeedsFood = ally.food == 0 ||
            (ally.food < 2 && ally.n.hunger > .72f && s.food >= 3);
        if (!recipientNeedsFood) return ActionOutcome::NoEffect;

        --s.food;
        ++ally.food;
        ++w.foodShared;
        bool gaveCreated = false, receivedCreated = false;
        Bond& giverBond = s.ensureBond(ally.entity, household ? RelationshipFamily : RelationshipFriend,
                                       &gaveCreated);
        Bond& receiverBond = ally.ensureBond(s.entity, household ? RelationshipFamily : RelationshipFriend,
                                            &receivedCreated);
        if (gaveCreated || receivedCreated)
            w.recordEvent(World::EventKind::RelationshipFormed, s.entity, ally.entity, s.pos);
        giverBond.trust = clamp01(giverBond.trust + .025f);
        receiverBond.trust = clamp01(receiverBond.trust + .045f);
        giverBond.closeness = clamp01(giverBond.closeness + .012f);
        receiverBond.closeness = clamp01(receiverBond.closeness + .018f);
        giverBond.obligation = clamp01(giverBond.obligation + .02f);
        receiverBond.obligation = clamp01(receiverBond.obligation + .045f);
        const std::uint64_t interactionTime = w.simSeconds == 0 ? 1 : w.simSeconds;
        giverBond.lastAidSeconds = receiverBond.lastAidSeconds = interactionTime;
        if (giverBond.interactionCount < UINT32_MAX) ++giverBond.interactionCount;
        if (receiverBond.interactionCount < UINT32_MAX) ++receiverBond.interactionCount;
        s.n.morale = clamp01(s.n.morale + .008f * s.t.empathy);
        ally.n.morale = clamp01(ally.n.morale + .012f);
        ally.n.stress = std::max(0.f, ally.n.stress - .025f);
        w.recordEvent(World::EventKind::FoodShared, s.entity, ally.entity, s.pos, 1.f);
        return ActionOutcome::Progress;
    }
    case Action::JoinGroup: {
        int target = p.friendIdx >= 0 ? p.friendIdx : p.allyIdx;
        if (target >= 0 && target < static_cast<int>(w.sv.size()) && w.sv[target].alive) {
            Survivor& ally = w.sv[target];
            if ((s.buildingSite != ally.buildingSite || s.floor != ally.floor) &&
                routeBuilding(w, s.pos, s.buildingSite, s.floor, ally.buildingSite, ally.floor,
                              s.speed() * 0.9f, dt))
                return ActionOutcome::Progress;
            moveToward(s.pos, w.sv[target].pos, s.speed() * 0.9f * dt);
            return ActionOutcome::Progress;
        }
        return ActionOutcome::NoTarget; }
    case Action::Commute: {
        const unsigned hour = w.hourOfDay();
        const bool onShift = !s.crisisEvacuating && !s.shelteringFromWork(w.simSeconds) &&
            (s.lifeStatus == LifeStatus::Employed || s.lifeStatus == LifeStatus::Student) && s.workSite >= 0 &&
            (s.nightShift ? (hour >= s.shiftStartHour || hour < s.shiftEndHour)
                          : (hour >= s.shiftStartHour && hour < s.shiftEndHour));
        const int destination = s.crisisEvacuating ? evacuationSiteFor(w, s) : (onShift ? s.workSite : s.homeSite);
        if (destination >= 0 && destination < static_cast<int>(w.loot.size())) {
            if (onShift && s.food == 0 && s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
                dist2(s.pos, w.loot[s.homeSite].pos) <= 3600.f && w.loot[s.homeSite].stock > 0) {
                --w.loot[s.homeSite].stock;
                ++s.food;
            }
            if (onShift && s.water < 3 && s.homeSite >= 0 &&
                s.homeSite < static_cast<int>(w.loot.size()) &&
                dist2(s.pos, w.loot[s.homeSite].pos) <= 3600.f &&
                w.loot[s.homeSite].waterStock > 0) {
                const int packed = std::min({3 - s.water, w.loot[s.homeSite].waterStock, 3});
                w.loot[s.homeSite].waterStock -= packed;
                s.water += packed;
                w.waterCollected += static_cast<std::uint64_t>(packed);
                w.recordEvent(World::EventKind::WaterCollected, s.entity,
                              w.loot[s.homeSite].entity, s.pos, static_cast<float>(packed));
            }
            const std::uint8_t targetFloor = onShift ? s.workFloor : 0;
            const int targetBuilding = w.loot[destination].type == SiteType::Park ? -1 : destination;
            if (routeBuilding(w, s.pos, s.buildingSite, s.floor, targetBuilding,
                              targetBuilding >= 0 ? targetFloor : 0,
                              s.speed(), dt, &s.roadSegmentHint, true))
                return ActionOutcome::Progress;
            if (s.buildingSite < 0 && s.inpatient) {
                s.inpatient = false;
                s.hospitalRoom = -1;
            }
            if (targetBuilding < 0) {
                moveToSiteByRoads(w, s.pos, s.roadSegmentHint, destination, s.speed() * dt);
                return ActionOutcome::Progress;
            }
            Vec target = w.loot[destination].pos;
            if (onShift) target.z += static_cast<float>(s.workFloor) * FLOOR_HEIGHT_M;
            moveToward(s.pos, target, s.speed() * dt);
            return ActionOutcome::Progress;
        }
        return ActionOutcome::NoTarget; }
    case Action::Work: {
        if (s.workSite < 0 || s.workSite >= static_cast<int>(w.loot.size()) || s.inpatient)
            return ActionOutcome::NoTarget;
        Loot& site = w.loot[s.workSite];
        const std::uint8_t targetFloor = s.workFloor;
        if (routeBuilding(w, s.pos, s.buildingSite, s.floor, s.workSite, targetFloor,
                          s.speed(), dt, &s.roadSegmentHint, true))
            return ActionOutcome::Progress;
        Vec workPosition = site.pos;
        workPosition.z += static_cast<float>(targetFloor) * FLOOR_HEIGHT_M;
        if (dist2(s.pos, workPosition) > 4.f) {
            moveToward(s.pos, workPosition, s.speed() * dt);
            return ActionOutcome::Progress;
        }

        if (site.type == SiteType::Farm && s.seedItems > 0) {
            site.seedStock += s.seedItems;
            w.farmSeedsDelivered += static_cast<std::uint64_t>(s.seedItems);
            w.recordEvent(World::EventKind::SeedDelivered, s.entity, site.entity, s.pos,
                          static_cast<float>(s.seedItems));
            s.seedItems = 0;
            s.farmInputTargetSite = -1;
        } else if (site.type == SiteType::PoultryFarm && s.feedItems > 0) {
            site.feedStock += s.feedItems;
            w.farmFeedDelivered += static_cast<std::uint64_t>(s.feedItems);
            w.recordEvent(World::EventKind::FeedDelivered, s.entity, site.entity, s.pos,
                          static_cast<float>(s.feedItems));
            s.feedItems = 0;
            s.farmInputTargetSite = -1;
        }

        if (s.lifeStatus == LifeStatus::Student) {
            w.studySeconds += static_cast<std::uint64_t>(dt);
        } else {
            site.staffedWorkSeconds += dt;
            const std::size_t occupation = static_cast<std::size_t>(s.occupation);
            if (occupation < w.workSecondsByOccupation.size())
                w.workSecondsByOccupation[occupation] += static_cast<std::uint64_t>(dt);
        }

        if ((site.type == SiteType::Hospital || site.type == SiteType::Clinic ||
             site.type == SiteType::Pharmacy) &&
            p.hurtIdx >= 0 && p.hurtIdx < static_cast<int>(w.sv.size()) && site.medicalStock > 0) {
            Survivor& patient = w.sv[p.hurtIdx];
            const std::uint64_t treatmentCooldown = 6 * SECONDS_PER_HOUR;
            const bool ready = (s.lastMedicalTreatment == 0 ||
                                w.simSeconds >= s.lastMedicalTreatment + treatmentCooldown) &&
                               (patient.lastMedicalTreatment == 0 ||
                                w.simSeconds >= patient.lastMedicalTreatment + treatmentCooldown);
            const bool visibleBite = patient.lastBiteSeconds > 0 &&
                w.simSeconds - patient.lastBiteSeconds < 6 * SECONDS_PER_HOUR &&
                (!patient.hidingWound || patient.infection == Survivor::InfectionState::Symptomatic);
            const bool sameWard = patient.alive && patient.buildingSite == s.workSite &&
                                  patient.floor == s.floor && (patient.hp < .92f || visibleBite);
            if (ready && sameWard) {
                --site.medicalStock;
                const float medicalSkill = s.skills[static_cast<int>(Skill::Medical)];
                patient.hp = std::min(1.f, patient.hp + .06f + .18f * medicalSkill);
                if (patient.infection == Survivor::InfectionState::Incubating) {
                    const std::uint64_t extension = static_cast<std::uint64_t>(
                        2 * SECONDS_PER_HOUR * medicalSkill);
                    patient.infectionSecondsRemaining += extension;
                    patient.infectionSymptomThresholdSeconds += extension;
                }
                if (visibleBite) patient.hidingWound = false;
                s.lastMedicalTreatment = patient.lastMedicalTreatment =
                    w.simSeconds == 0 ? 1 : w.simSeconds;
                ++w.workplaceMedicalTreatments;
                bool helperCreated = false, patientCreated = false;
                Bond& helperBond = s.ensureBond(patient.entity, RelationshipAcquaintance, &helperCreated);
                Bond& patientBond = patient.ensureBond(s.entity, RelationshipAcquaintance, &patientCreated);
                if (helperCreated || patientCreated)
                    w.recordEvent(World::EventKind::RelationshipFormed, s.entity, patient.entity, s.pos);
                helperBond.trust = clamp01(helperBond.trust + .015f);
                patientBond.trust = clamp01(patientBond.trust + .035f);
                helperBond.obligation = clamp01(helperBond.obligation + .01f);
                patientBond.obligation = clamp01(patientBond.obligation + .025f);
                w.recordEvent(World::EventKind::AidGiven, s.entity, patient.entity, s.pos, 1.f);
            }
        }

        bool farmProductionBlockedByInputs = false;
        if (site.type == SiteType::Farm || site.type == SiteType::PoultryFarm) {
            const bool animalOperation = site.type == SiteType::PoultryFarm;
            const float skill = s.skills[static_cast<int>(animalOperation ? Skill::AnimalCare : Skill::Farming)];
            const float equipment = s.toolItems > 0 ? 1.12f : 1.f;
            const float livestockFactor = !animalOperation ? 1.f :
                (site.livestock > 0 ? 1.f : 0.f);
            const float mealWork = site.dailyFoodProduction * (dt / (8.f * SECONDS_PER_HOUR)) *
                                   (1.f + .30f * skill) * equipment * livestockFactor;
            float suppliedMealWork = mealWork;
            if (animalOperation) {
                const float availableFeed = std::max(0.f,
                    static_cast<float>(site.feedStock) - site.feedUseRemainder);
                suppliedMealWork = std::min(mealWork,
                    availableFeed / POULTRY_FEED_UNITS_PER_MEAL);
                site.feedUseRemainder += suppliedMealWork * POULTRY_FEED_UNITS_PER_MEAL;
                const int feedConsumed = std::min(site.feedStock,
                    static_cast<int>(std::floor(site.feedUseRemainder + 1e-6f)));
                site.feedStock -= feedConsumed;
                site.feedUseRemainder = std::max(0.f, site.feedUseRemainder - feedConsumed);
                w.farmFeedUnitsConsumed += static_cast<std::uint64_t>(feedConsumed);
            } else {
                const float availableSeedMeals = std::max(0.f,
                    (static_cast<float>(site.seedStock) - site.seedUseRemainder) *
                    FARM_SEED_MEALS_PER_UNIT);
                suppliedMealWork = std::min(mealWork, availableSeedMeals);
                site.seedUseRemainder += suppliedMealWork / FARM_SEED_MEALS_PER_UNIT;
                const int seedsConsumed = std::min(site.seedStock,
                    static_cast<int>(std::floor(site.seedUseRemainder + 1e-6f)));
                site.seedStock -= seedsConsumed;
                site.seedUseRemainder = std::max(0.f, site.seedUseRemainder - seedsConsumed);
                w.farmSeedUnitsConsumed += static_cast<std::uint64_t>(seedsConsumed);
            }
            farmProductionBlockedByInputs = (animalOperation && site.livestock <= 0) ||
                                            (mealWork > 0.f && suppliedMealWork <= 0.f);
            site.foodProductionRemainder += suppliedMealWork;
            const int produced = static_cast<int>(site.foodProductionRemainder);
            if (produced > 0) {
                site.stock += produced;
                site.foodProductionRemainder -= static_cast<float>(produced);
                w.foodProduced += static_cast<std::uint64_t>(produced);
                w.farmFoodProduced += static_cast<std::uint64_t>(produced);
            }

            // An active farm is also a staffed workplace with direct access
            // to its own food and water. Taking a meal or drink during work
            // keeps essential crews from leaving the fields for basic needs;
            // each portion and liter still comes from the site's finite stock.
            if (s.n.hunger >= .65f && w.simSeconds >= s.lastMealSeconds &&
                w.simSeconds - s.lastMealSeconds >= MIN_MEAL_INTERVAL_SECONDS) {
                bool mealTaken = false;
                if (s.food > 0) {
                    --s.food;
                    ++w.foodEatenFromCarry;
                    mealTaken = true;
                } else if (site.stock > 0) {
                    --site.stock;
                    ++w.foodEatenAtPublicSite;
                    mealTaken = true;
                }
                if (mealTaken) {
                    ++w.foodEaten;
                    s.lastMealSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
                    s.n.hunger = std::max(0.f, s.n.hunger - HUNGER_RELIEF_PER_MEAL);
                    s.nutritionReserveDays = std::min(BODY_RESERVE_MAX_DAYS,
                        s.nutritionReserveDays + 1.f / MEALS_PER_RATION_DAY);
                }
            }
            const bool workDrinkDue = s.n.thirst >= .55f ||
                s.hydrationReserveDays < WATER_RESERVE_MAX_DAYS - .25f;
            if (workDrinkDue && w.simSeconds >= s.lastDrinkSeconds &&
                w.simSeconds - s.lastDrinkSeconds >= MIN_DRINK_INTERVAL_SECONDS) {
                bool drinkTaken = false;
                EntityId sourceEntity{};
                if (s.water > 0) {
                    --s.water;
                    ++w.waterDrunkFromCarry;
                    drinkTaken = true;
                } else if (site.waterStock > 0) {
                    --site.waterStock;
                    ++w.waterDrunkAtSite;
                    sourceEntity = site.entity;
                    drinkTaken = true;
                }
                if (drinkTaken) {
                    s.lastDrinkSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
                    s.n.thirst = std::max(0.f, s.n.thirst - THIRST_RELIEF_PER_LITER);
                    s.hydrationReserveDays = std::min(WATER_RESERVE_MAX_DAYS,
                        s.hydrationReserveDays + 1.f / WATER_UNITS_PER_DAY);
                    ++w.waterDrunk;
                    w.recordEvent(World::EventKind::WaterDrunk, s.entity, sourceEntity,
                                  s.pos, 1.f);
                }
            }
        }
        return farmProductionBlockedByInputs ? ActionOutcome::NoResource : ActionOutcome::Progress;
    }
    case Action::Explore:
        if (s.buildingSite >= 0 && routeBuilding(w, s.pos, s.buildingSite, s.floor,
                                                  -1, 0, s.speed() * 0.6f, dt))
            return ActionOutcome::Progress;
        walk(w, s.pos, s.heading, s.speed() * 0.6f, dt, s.id, 0x5355525657414c4bULL);
        return ActionOutcome::Progress;
    default: return ActionOutcome::NoEffect;
    }
}

// ---------------- ZOMBIE ACTIONS ----------------
ActionOutcome zact(World& w, int zi, const ZPercept& p, float elapsedSeconds) {
    Zombie& z = w.zb[zi];
    const float dt = std::max(1.f, elapsedSeconds);
    float spd = z.t.speed * (1.f + 0.3f * z.frenzy);
    switch (z.cur) {
    case ZAction::Wander:
        if (z.buildingSite >= 0 && routeBuilding(w, z.pos, z.buildingSite, z.floor,
                                                 -1, 0, z.t.speed * 0.35f, dt))
            return ActionOutcome::Progress;
        walk(w, z.pos, z.heading, z.t.speed * 0.35f, dt, z.id, 0x5a4f4d4257414c4bULL);
        return ActionOutcome::Progress;
    case ZAction::Chase:
        if (p.preyIdx >= 0) {
            if ((p.preyNeedsStairs || p.preyNeedsEntrance) &&
                routeBuilding(w, z.pos, z.buildingSite, z.floor, p.preyBuilding,
                              p.preyFloor, spd, dt, nullptr, false, &z)) {
                emitZombieGroan(w, z);
                return ActionOutcome::Progress;
            }
            moveToward(z.pos, p.preyPos, spd * dt);
            emitZombieGroan(w, z);
            return ActionOutcome::Progress;
        }
        emitZombieGroan(w, z);
        return ActionOutcome::NoTarget;
    case ZAction::Attack:
        if (p.preyIdx < 0 || p.preyIdx >= static_cast<int>(w.sv.size())) {
            ++w.combat.zombieAttackNoTarget;
            emitZombieGroan(w, z);
            return ActionOutcome::NoTarget;
        }
        {
            Survivor& prey = w.sv[p.preyIdx];
            if (!prey.alive) {
                ++w.combat.zombieAttackDeadTarget;
                return ActionOutcome::NoTarget;
            }
            // Resolve target validity before cooldown so stale dead-target
            // snapshots do not get reported as attacks still recovering.
            if (z.lastAttackAttemptSeconds > 0 &&
                (w.simSeconds < z.lastAttackAttemptSeconds ||
                 w.simSeconds - z.lastAttackAttemptSeconds < 8 * SIM_SECONDS_PER_TICK)) {
                ++w.combat.zombieAttackCooldownBlocked;
                emitZombieGroan(w, z);
                return ActionOutcome::NoEffect;
            }
            // A lunge consumes the same recovery whether it connects or the
            // survivor slips out of reach during this resolve interval.
            z.lastAttackAttemptSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
            constexpr float biteReachMeters = 1.2f;
            if (dist2(z.pos, prey.pos) > biteReachMeters * biteReachMeters) {
                ++w.combat.zombieAttackOutOfReach;
                return ActionOutcome::NoEffect;
            }
            // Only so many bodies fit around one person. Zombies beyond the
            // nearest few are crowded out and must wait for a gap.
            constexpr int maxSimultaneousAttackers = 4;
            const float ownD2 = dist2(z.pos, prey.pos);
            int closer = 0;
            w.zombieGrid.forEach(prey.pos, biteReachMeters, biteReachMeters, [&](int j) {
                if (j == zi || j < 0 || j >= static_cast<int>(w.zb.size()) || !w.zb[j].alive) return;
                const float d2 = dist2(w.zb[j].pos, prey.pos);
                if (d2 > biteReachMeters * biteReachMeters) return;
                if (d2 < ownD2 || (d2 == ownD2 && j < zi)) ++closer;
            });
            if (closer >= maxSimultaneousAttackers) {
                ++w.combat.zombieAttackCrowdBlocked;
                return ActionOutcome::NoEffect;
            }
            const bool preyWasUninfected = prey.infection == Survivor::InfectionState::None;
            prey.lastBiteSeconds = w.simSeconds == 0 ? 1 : w.simSeconds;
            prey.lastBiteSource = z.entity;
            // A connected bite is direct evidence for the victim even when
            // the infection roll fails or the wound is later concealed.
            prey.outbreakAwareness = std::max(prey.outbreakAwareness, .48f);
            recordOutbreakEvidence(w, prey,
                crisisEvidenceBit(CrisisEvidence::Bitten), z.entity);
            ++w.bites; // connected bite attempts; infection is a separate outcome
            if (prey.infection == Survivor::InfectionState::None)
                ++w.combat.zombieBitesOnUninfected;
            else
                ++w.combat.zombieBitesOnInfected;
            const float biteChance = std::min(.90f, .45f + .35f * z.t.aggression + .08f * z.frenzy);
            w.recordEvent(World::EventKind::BiteAttempt, z.entity, prey.entity, z.pos, biteChance);
            if (prey.infection == Survivor::InfectionState::None) {
                if (w.rnd01() < biteChance) {
                    prey.infection = Survivor::InfectionState::Incubating;
                    prey.biteSeverity = w.rnd(.35f, 1.f);
                    prey.infectionOriginPos = prey.pos;
                    const float incubationHours = std::min(12.f,
                        incubationHoursFromRoll(w.rnd01()) * (1.f + .25f * (1.f - prey.hp)));
                    prey.infectionSecondsRemaining = static_cast<std::uint64_t>(incubationHours * SECONDS_PER_HOUR);
                    prey.infectionLastUpdateSeconds = w.simSeconds;
                    prey.infectionSymptomThresholdSeconds = prey.infectionSecondsRemaining * 3 / 10;
                    prey.hidingWound = w.rnd01() < .5f;
                    prey.outbreakAwareness = std::max(prey.outbreakAwareness, .62f);
                    ++w.infections;
                    ++w.biteInfections;
                    w.recordEvent(World::EventKind::InfectionStarted, z.entity,
                                  prey.entity, prey.pos, prey.biteSeverity);
                } else {
                    ++w.biteFailedRolls;
                }
            } else {
                ++w.repeatBiteAttempts;
            }
            const float hpBeforeBite = prey.hp;
            const float damage = .10f + .08f * z.t.aggression;
            prey.hp -= damage;
            w.combat.zombieBiteDamage += damage;
            if (prey.hp <= 0.f && prey.deathCause != Survivor::DeathCause::Infection)
                prey.deathCause = Survivor::DeathCause::Zombie;
            if (hpBeforeBite > 0.f && prey.hp <= 0.f)
                ++w.combat.zombieLethalBites;
            if (preyWasUninfected) {
                // Keep a small episodic memory for nearby witnesses. If this
                // person later becomes symptomatic, observers can infer the
                // bite link using their own medical/awareness skill.
                w.survivorGrid.forEach(prey.pos, 40.f, 8.f, [&](int observerIndex) {
                    if (observerIndex < 0 || observerIndex >= static_cast<int>(w.sv.size()) ||
                        observerIndex == p.preyIdx) return;
                    Survivor& observer = w.sv[observerIndex];
                    if (!observer.alive) return;
                    const bool sameSpace =
                        (observer.buildingSite < 0 && prey.buildingSite < 0) ||
                        (observer.buildingSite >= 0 && observer.buildingSite == prey.buildingSite &&
                         observer.floor == prey.floor);
                    if (!sameSpace || dist2(observer.pos, prey.pos) > observer.sight() * observer.sight())
                        return;
                    observer.rememberWitnessedBite(prey.entity, w.simSeconds);
                    observer.outbreakAwareness = clamp01(observer.outbreakAwareness +
                        .12f * (1.f - observer.outbreakAwareness));
                    recordOutbreakEvidence(w, observer,
                        crisisEvidenceBit(CrisisEvidence::BiteSeen), z.entity);
                });
            }
            emitZombieGroan(w, z);
            return ActionOutcome::Progress;
        }
    case ZAction::Investigate:
        if (p.noise > 0.f) {
            if (p.noiseNeedsDoor && routeBuilding(w, z.pos, z.buildingSite, z.floor,
                                                  p.noiseBuilding, p.noiseFloor,
                                                  spd * 0.6f, dt, nullptr, false, &z))
                return ActionOutcome::Progress;
            moveToward(z.pos, p.noisePos, spd * 0.6f * dt);
            return ActionOutcome::Progress;
        }
        return ActionOutcome::NoTarget;
    case ZAction::Hunt:
        // A scent target is the survivor's latest known position. Use it directly
        // so the zombie closes distance instead of drifting toward an old trail.
        // Zombies move with more purpose while hunting than while wandering.
        if (p.scentNeedsDoor &&
            routeBuilding(w, z.pos, z.buildingSite, z.floor, p.scentBuilding,
                          p.scentFloor, spd, dt, nullptr, false, &z))
            return ActionOutcome::Progress;
        moveToward(z.pos, p.scentIdx >= 0 ? p.scentPos : z.target, spd * 1.15f * dt);
        if (dist2(z.pos, z.target) < 4.f && p.scentIdx < 0) {
            z.hasTarget = false;
            z.targetAge = 1e9f;
        }
        return z.hasTarget ? ActionOutcome::Progress : ActionOutcome::NoTarget;
    case ZAction::Herd:
        if (p.herdCount > 0) { moveToward(z.pos, p.herdPos, z.t.speed * 0.4f * dt); return ActionOutcome::Progress; }
        return ActionOutcome::NoTarget;
    default: return ActionOutcome::NoEffect;
    }
}
