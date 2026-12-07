#include "sim/sim.h"
#include "sim/supply.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numeric>
#include <unordered_map>

namespace {
struct RegionSeed { const char* name; float x, y, share, radius; };
// Settlement anchors are approximate county references. Shares are scenario
// weights (with the unsplit rural area holding the remainder), not census
// block counts; exact GIS and ACS placement is a later import layer.
constexpr RegionSeed REGIONS[] = {
    {"Neosho", 0.50f, 0.50f, 0.226f, 1900.f},
    {"Seneca", 0.17f, 0.27f, 0.037f, 850.f},
    {"Granby", 0.66f, 0.74f, 0.032f, 700.f},
    {"Goodman", 0.20f, 0.77f, 0.020f, 650.f},
    {"Diamond", 0.79f, 0.67f, 0.012f, 550.f},
    {"Fairview", 0.69f, 0.39f, 0.008f, 500.f},
    {"Stella", 0.88f, 0.29f, 0.005f, 450.f}
};

Vec point(float x, float y) { return {x * WORLD_WIDTH_M, y * WORLD_HEIGHT_M}; }

struct RoadNodeKey {
    std::int64_t xCm, yCm, zCm;
    bool operator==(const RoadNodeKey& other) const noexcept {
        return xCm == other.xCm && yCm == other.yCm && zCm == other.zCm;
    }
};

struct RoadNodeKeyHash {
    std::size_t operator()(const RoadNodeKey& key) const noexcept {
        std::size_t value = std::hash<std::int64_t>{}(key.xCm);
        value ^= std::hash<std::int64_t>{}(key.yCm) + 0x9e3779b9u + (value << 6) + (value >> 2);
        value ^= std::hash<std::int64_t>{}(key.zCm) + 0x9e3779b9u + (value << 6) + (value >> 2);
        return value;
    }
};

using RoadNodeIndex = std::unordered_map<RoadNodeKey, std::uint32_t, RoadNodeKeyHash>;

RoadNodeKey roadNodeKey(Vec p) {
    return {std::llround(p.x * 100.f), std::llround(p.y * 100.f),
            std::llround(p.z * 100.f)};
}

std::uint32_t ensureRoadNode(World& w, RoadNodeIndex& index, Vec p) {
    const RoadNodeKey base = roadNodeKey(p);
    constexpr float SNAP_TOLERANCE_M = 0.02f;
    // Intersections computed through different segment parameterizations can
    // land a few millimeters apart, including at shared original endpoints.
    // Search adjacent centimeter buckets and reuse a truly nearby same-level
    // node instead of letting rounding boundaries split the graph.
    for (std::int64_t dx = -2; dx <= 2; ++dx)
        for (std::int64_t dy = -2; dy <= 2; ++dy)
            for (std::int64_t dz = -2; dz <= 2; ++dz) {
                const auto found = index.find({base.xCm + dx, base.yCm + dy, base.zCm + dz});
                if (found != index.end() && dist2(w.roadNodes[found->second].pos, p) <=
                                                SNAP_TOLERANCE_M * SNAP_TOLERANCE_M)
                    return found->second;
            }
    const auto id = static_cast<std::uint32_t>(w.roadNodes.size());
    w.roadNodes.push_back({id, p, 0});
    index.emplace(base, id);
    return id;
}

void addRoadSegment(World& w, RoadNodeIndex& index,
                    Vec a, Vec b, std::uint8_t roadClass, bool paved, const std::string& name) {
    if (dist2(a, b) < 0.0001f) return;
    Road road;
    road.id = static_cast<std::uint32_t>(w.roads.size());
    road.nodeA = ensureRoadNode(w, index, a);
    road.nodeB = ensureRoadNode(w, index, b);
    // Use the graph's canonical node coordinates at segment ends. This keeps
    // independently calculated line intersections geometrically coincident.
    road.a = w.roadNodes[road.nodeA].pos;
    road.b = w.roadNodes[road.nodeB].pos;
    road.classId = roadClass; road.paved = paved; road.name = name;
    static constexpr float WIDTHS_M[] = {12.f, 8.f, 5.f, 6.f};
    static constexpr std::uint8_t SPEEDS_KPH[] = {90, 65, 35, 35};
    road.widthM = WIDTHS_M[std::min<std::size_t>(roadClass, 3)];
    road.speedLimitKph = SPEEDS_KPH[std::min<std::size_t>(roadClass, 3)];
    if (!paved) road.speedLimitKph = std::min<std::uint8_t>(road.speedLimitKph, 40);
    ++w.roadNodes[road.nodeA].degree;
    ++w.roadNodes[road.nodeB].degree;
    w.roads.push_back(std::move(road));
}

void addRoadPolyline(World& w, RoadNodeIndex& index,
                     std::initializer_list<Vec> points, std::uint8_t roadClass,
                     bool paved, const std::string& name) {
    if (points.size() < 2) return;
    auto previous = points.begin();
    for (auto current = std::next(previous); current != points.end(); ++previous, ++current)
        addRoadSegment(w, index, *previous, *current, roadClass, paved, name);
}

void addTownStreetGrid(World& w, RoadNodeIndex& index,
                       Vec center, float radiusM, float spacingM, const std::string& town) {
    const int extentCount = std::max(1, static_cast<int>(radiusM / spacingM));
    std::vector<float> offsets;
    for (int i = -extentCount; i <= extentCount; ++i)
        offsets.push_back(static_cast<float>(i) * spacingM);

    // Build every street as short edges between junctions. The resulting
    // node IDs are shared where the east-west and north-south streets cross.
    for (const float xOffset : offsets) {
        const float halfLength = std::sqrt(std::max(0.f, radiusM * radiusM - xOffset * xOffset));
        std::vector<float> ys{-halfLength};
        for (const float yOffset : offsets)
            if (yOffset > -halfLength && yOffset < halfLength) ys.push_back(yOffset);
        ys.push_back(halfLength);
        for (std::size_t i = 1; i < ys.size(); ++i)
            addRoadSegment(w, index, {center.x + xOffset, center.y + ys[i - 1]},
                           {center.x + xOffset, center.y + ys[i]}, 3, true, town + " local street");
    }
    for (const float yOffset : offsets) {
        const float halfLength = std::sqrt(std::max(0.f, radiusM * radiusM - yOffset * yOffset));
        std::vector<float> xs{-halfLength};
        for (const float xOffset : offsets)
            if (xOffset > -halfLength && xOffset < halfLength) xs.push_back(xOffset);
        xs.push_back(halfLength);
        for (std::size_t i = 1; i < xs.size(); ++i)
            addRoadSegment(w, index, {center.x + xs[i - 1], center.y + yOffset},
                           {center.x + xs[i], center.y + yOffset}, 3, true, town + " local street");
    }
}

void addRuralRoadGrid(World& w, RoadNodeIndex& index, Vec anchor) {
    // A low-density township-road pattern gives dispersed farms and homes a
    // nearby route. It is deliberately generalized and is not a surveyed
    // reconstruction; the central crossing ties it into the Neosho corridor.
    static constexpr float AXES[] = {.05f, .16f, .27f, .38f, .50f, .62f, .73f, .84f, .95f};
    Vec junctions[9][9];
    for (int y = 0; y < 9; ++y) {
        for (int x = 0; x < 9; ++x) {
            Vec p = point(AXES[x], AXES[y]);
            if (x != 4 || y != 4) {
                const float phase = static_cast<float>(x * 13 + y * 29);
                p.x += std::sin(phase * .71f) * 170.f;
                p.y += std::cos(phase * .53f) * 170.f;
            }
            junctions[y][x] = p;
        }
    }
    junctions[4][4] = anchor;
    for (int y = 0; y < 9; ++y)
        for (int x = 1; x < 9; ++x)
            addRoadSegment(w, index, junctions[y][x - 1], junctions[y][x],
                           2, false, "Rural township gravel road");
    for (int x = 0; x < 9; ++x)
        for (int y = 1; y < 9; ++y)
            addRoadSegment(w, index, junctions[y - 1][x], junctions[y][x],
                           2, false, "Rural township gravel road");
}

void planarizeRoadNetwork(World& w, RoadNodeIndex& index) {
    const std::vector<Road> originals = w.roads;
    std::vector<std::vector<float>> splitAt(originals.size(), std::vector<float>{0.f, 1.f});
    auto cross = [](float ax, float ay, float bx, float by) { return ax * by - ay * bx; };
    constexpr float EPS = 1e-5f;
    for (std::size_t i = 0; i < originals.size(); ++i) {
        const Road& a = originals[i];
        const float rx = a.b.x - a.a.x, ry = a.b.y - a.a.y;
        for (std::size_t j = i + 1; j < originals.size(); ++j) {
            const Road& b = originals[j];
            const float sx = b.b.x - b.a.x, sy = b.b.y - b.a.y;
            const float denominator = cross(rx, ry, sx, sy);
            if (std::abs(denominator) < 1e-4f) continue; // parallel or collinear
            const float qx = b.a.x - a.a.x, qy = b.a.y - a.a.y;
            const float t = cross(qx, qy, sx, sy) / denominator;
            const float u = cross(qx, qy, rx, ry) / denominator;
            if (t < -EPS || t > 1.f + EPS || u < -EPS || u > 1.f + EPS) continue;
            const float zA = a.a.z + (a.b.z - a.a.z) * t;
            const float zB = b.a.z + (b.b.z - b.a.z) * u;
            if (std::abs(zA - zB) > 0.02f) continue; // grade-separated crossing
            if (t > EPS && t < 1.f - EPS) splitAt[i].push_back(std::clamp(t, 0.f, 1.f));
            if (u > EPS && u < 1.f - EPS) splitAt[j].push_back(std::clamp(u, 0.f, 1.f));
        }
    }

    w.roads.clear();
    w.roadNodes.clear();
    index.clear();
    for (std::size_t i = 0; i < originals.size(); ++i) {
        const Road& original = originals[i];
        std::vector<float>& cuts = splitAt[i];
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end(), [](float a, float b) {
            return std::abs(a - b) < 1e-5f;
        }), cuts.end());
        for (std::size_t cut = 1; cut < cuts.size(); ++cut) {
            const float t0 = cuts[cut - 1], t1 = cuts[cut];
            const Vec a{original.a.x + (original.b.x - original.a.x) * t0,
                        original.a.y + (original.b.y - original.a.y) * t0,
                        original.a.z + (original.b.z - original.a.z) * t0};
            const Vec b{original.a.x + (original.b.x - original.a.x) * t1,
                        original.a.y + (original.b.y - original.a.y) * t1,
                        original.a.z + (original.b.z - original.a.z) * t1};
            addRoadSegment(w, index, a, b, original.classId, original.paved, original.name);
            Road& segment = w.roads.back();
            segment.widthM = original.widthM;
            segment.speedLimitKph = original.speedLimitKph;
        }
    }
}

struct RoadProjection {
    int segment = -1;
    float distance2 = std::numeric_limits<float>::max();
    Vec pos;
};

RoadProjection projectToRoad(Vec pos, const Road& road) {
    const float dx = road.b.x - road.a.x;
    const float dy = road.b.y - road.a.y;
    const float length2 = dx * dx + dy * dy;
    const float t = length2 > 1.f
        ? std::clamp(((pos.x - road.a.x) * dx + (pos.y - road.a.y) * dy) / length2, 0.f, 1.f)
        : 0.f;
    const Vec projection{road.a.x + t * dx, road.a.y + t * dy,
                         road.a.z + t * (road.b.z - road.a.z)};
    return {static_cast<int>(road.id), dist2XY(pos, projection), projection};
}

RoadProjection nearestRoadProjection(World& w, Vec pos) {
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
            ++w.roadAttachProjectionTests;
            const RoadProjection candidate = projectToRoad(pos, w.roads[roadId]);
            if (candidate.distance2 < nearest.distance2) nearest = candidate;
        }
        const float outsideDistance = w.roadGrid.distanceToOutside(pos, ring);
        if (nearest.segment >= 0 && nearest.distance2 <= outsideDistance * outsideDistance)
            return nearest;
        if (outsideDistance <= 0.f) break;
    }

    // A road segment indexed only outside the nominal map bounds is unusual,
    // but preserving an exact fallback keeps imported geometry safe.
    if (!w.roads.empty()) ++w.roadAttachFullScans;
    for (const Road& road : w.roads) {
        ++w.roadAttachProjectionTests;
        const RoadProjection candidate = projectToRoad(pos, road);
        if (candidate.distance2 < nearest.distance2) nearest = candidate;
    }
    return nearest;
}

void attachSitesToRoads(World& w) {
    for (Loot& site : w.loot) {
        const RoadProjection nearest = nearestRoadProjection(w, site.entrancePos);
        site.roadAccessSegmentId = nearest.segment;
        site.roadAccessPos = nearest.pos;
        site.roadAccessDistanceM = nearest.segment >= 0 ? std::sqrt(nearest.distance2) : 0.f;
    }
}

void buildRoadRoutes(World& w) {
    const std::size_t nodeCount = w.roadNodes.size();
    w.roadRouteNodeCount = nodeCount;
    if (nodeCount == 0 || nodeCount >= std::numeric_limits<std::uint16_t>::max()) return;
    const std::size_t routeCells = nodeCount * nodeCount;
    const auto unreachable = std::numeric_limits<std::uint16_t>::max();
    w.roadRouteDistance.assign(routeCells, std::numeric_limits<float>::infinity());
    w.roadNextNode.assign(routeCells, unreachable);
    w.roadNextSegment.assign(routeCells, unreachable);

    struct Edge { std::uint16_t to, segment; float cost; };
    std::vector<std::vector<Edge>> adjacency(nodeCount);
    for (const Road& road : w.roads) {
        const float length = std::sqrt(dist2XY(road.a, road.b));
        const float surfaceFactor = road.paved ? 1.f : 1.08f;
        adjacency[road.nodeA].push_back({static_cast<std::uint16_t>(road.nodeB),
                                        static_cast<std::uint16_t>(road.id), length * surfaceFactor});
        adjacency[road.nodeB].push_back({static_cast<std::uint16_t>(road.nodeA),
                                        static_cast<std::uint16_t>(road.id), length * surfaceFactor});
    }

    using QueueItem = std::pair<float, std::uint16_t>;
    for (std::size_t source = 0; source < nodeCount; ++source) {
        std::vector<float> distance(nodeCount, std::numeric_limits<float>::infinity());
        std::vector<std::uint16_t> firstNode(nodeCount, unreachable);
        std::vector<std::uint16_t> firstSegment(nodeCount, unreachable);
        std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<QueueItem>> queue;
        distance[source] = 0.f;
        firstNode[source] = static_cast<std::uint16_t>(source);
        queue.push({0.f, static_cast<std::uint16_t>(source)});
        while (!queue.empty()) {
            const auto [currentDistance, current] = queue.top();
            queue.pop();
            if (currentDistance != distance[current]) continue;
            for (const Edge& edge : adjacency[current]) {
                const float candidate = currentDistance + edge.cost;
                if (candidate + 1e-3f >= distance[edge.to]) continue;
                distance[edge.to] = candidate;
                firstNode[edge.to] = current == source ? edge.to : firstNode[current];
                firstSegment[edge.to] = current == source ? edge.segment : firstSegment[current];
                queue.push({candidate, edge.to});
            }
        }
        const std::size_t row = source * nodeCount;
        std::copy(distance.begin(), distance.end(), w.roadRouteDistance.begin() + row);
        std::copy(firstNode.begin(), firstNode.end(), w.roadNextNode.begin() + row);
        std::copy(firstSegment.begin(), firstSegment.end(), w.roadNextSegment.begin() + row);
    }
}

Vec hospitalBedPosition(const Loot& hospital, int bedSlot, std::uint8_t& floor) {
    const int bedsPerFloor = std::max(1, (hospital.bedCount + hospital.floorCount - 1) / hospital.floorCount);
    floor = static_cast<std::uint8_t>(std::min<int>(hospital.floorCount - 1, bedSlot / bedsPerFloor));
    const int slotOnFloor = bedSlot % bedsPerFloor;
    const int column = slotOnFloor % 8;
    const int row = slotOnFloor / 8;
    return {hospital.pos.x + (column - 3.5f) * 3.f,
            hospital.pos.y + (row - 2.f) * 3.5f,
            hospital.pos.z + static_cast<float>(floor) * FLOOR_HEIGHT_M};
}

Vec hospitalStaffPosition(const Loot& hospital, int workerSlot, std::uint8_t floor) {
    const int column = workerSlot % 6;
    const int row = (workerSlot / 6) % 6;
    return {hospital.pos.x + (column - 2.5f) * 5.f,
            hospital.pos.y + (row - 2.5f) * 5.f,
            hospital.pos.z + static_cast<float>(floor) * FLOOR_HEIGHT_M};
}

int weightedChoice(World& w, const float* weights, int count) {
    float total = 0.f;
    for (int i = 0; i < count; ++i) total += weights[i];
    float r = w.rnd(0.f, total);
    for (int i = 0; i < count; ++i) { r -= weights[i]; if (r <= 0.f) return i; }
    return count - 1;
}

Vec inRegion(World& w, int region) {
    // Index 7 is the dispersed rural region; it intentionally has no town
    // anchor in REGIONS. Handle it here so a future caller cannot index past
    // the named-region table (which previously corrupted farm coordinates).
    if (region == 7) return point(w.rnd(.05f, .95f), w.rnd(.05f, .95f));
    if (region < 0 || region >= 7) return point(.50f, .50f);
    const RegionSeed& r = REGIONS[region];
    const float radius = region == 0 ? r.radius : r.radius * 1.6f;
    Vec p{r.x * WORLD_WIDTH_M + w.rnd(-radius, radius),
          r.y * WORLD_HEIGHT_M + w.rnd(-radius, radius)};
    p.x = std::max(0.f, std::min(WORLD_WIDTH_M, p.x));
    p.y = std::max(0.f, std::min(WORLD_HEIGHT_M, p.y));
    return p;
}

int addSite(World& w, Vec p, SiteType type, std::string name, int stock, int capacity = 1) {
    Loot s;
    s.id = static_cast<int>(w.loot.size()); s.pos = p; s.type = type;
    const float entranceAngle = static_cast<float>(s.id + 1) * 2.39996323f;
    s.rotationDeg = std::fmod(entranceAngle * 57.2957795f, 180.f);
    const float entranceOffset = type == SiteType::Home ? 6.f :
        (type == SiteType::Farm || type == SiteType::PoultryFarm ? 20.f : 12.f);
    s.entrancePos = {std::clamp(p.x + std::cos(entranceAngle) * entranceOffset, 0.f, WORLD_WIDTH_M),
                     std::clamp(p.y + std::sin(entranceAngle) * entranceOffset, 0.f, WORLD_HEIGHT_M),
                     p.z};
    s.stairwellPos = p;
    s.name = std::move(name); s.stock = stock; s.capacity = capacity;
    switch (type) {
    case SiteType::Home: s.footprintWidthM = 12.f; s.footprintDepthM = 10.f; break;
    case SiteType::Grocery: s.footprintWidthM = 48.f; s.footprintDepthM = 34.f; break;
    case SiteType::Convenience: case SiteType::Pharmacy: case SiteType::Bank:
    case SiteType::GunStore: s.footprintWidthM = 24.f; s.footprintDepthM = 18.f; break;
    case SiteType::Restaurant: case SiteType::Clinic: case SiteType::VeterinaryClinic:
        s.footprintWidthM = 32.f; s.footprintDepthM = 24.f; break;
    case SiteType::Hospital: s.footprintWidthM = 130.f; s.footprintDepthM = 92.f; break;
    case SiteType::School: s.footprintWidthM = 75.f; s.footprintDepthM = 52.f; break;
    case SiteType::Police: case SiteType::Fire: case SiteType::Utility:
        s.footprintWidthM = 38.f; s.footprintDepthM = 28.f; break;
    case SiteType::Farm: s.footprintWidthM = 42.f; s.footprintDepthM = 26.f; break;
    case SiteType::PoultryFarm: s.footprintWidthM = 64.f; s.footprintDepthM = 34.f; break;
    case SiteType::FeedStore: case SiteType::FarmSupply: case SiteType::Hardware:
        s.footprintWidthM = 42.f; s.footprintDepthM = 30.f; break;
    case SiteType::Warehouse: case SiteType::FoodWarehouse:
        s.footprintWidthM = 90.f; s.footprintDepthM = 58.f; break;
    case SiteType::Factory: case SiteType::FoodProcessor:
        s.footprintWidthM = 92.f; s.footprintDepthM = 60.f; break;
    case SiteType::GasStation: case SiteType::AutoRepair:
        s.footprintWidthM = 38.f; s.footprintDepthM = 30.f; break;
    case SiteType::Government: case SiteType::Church:
        s.footprintWidthM = 48.f; s.footprintDepthM = 34.f; break;
    case SiteType::Motel: s.footprintWidthM = 68.f; s.footprintDepthM = 30.f; break;
    case SiteType::Lumberyard: s.footprintWidthM = 55.f; s.footprintDepthM = 40.f; break;
    case SiteType::Park: s.footprintWidthM = 70.f; s.footprintDepthM = 70.f; break;
    case SiteType::WaterSource: s.footprintWidthM = 0.f; s.footprintDepthM = 0.f; break;
    case SiteType::COUNT: break;
    }
    if (type == SiteType::Hospital) {
        s.floorCount = 8;
        s.bedCount = 260;
        // The prototype hospital uses one explicit public entrance and one
        // vertical stair core. Rooms remain abstract, but agents cannot move
        // directly through the floors to reach another level.
        s.entrancePos = {p.x - 25.f, p.y, p.z};
        s.stairwellPos = p;
        s.rotationDeg = 0.f;
    }
    s.medicalStock = type == SiteType::Hospital ? 600 :
        (type == SiteType::Clinic ? 120 :
         (type == SiteType::Pharmacy ? 50 + static_cast<int>(w.rnd(0.f, 120.f)) :
          (type == SiteType::VeterinaryClinic ? 30 + static_cast<int>(w.rnd(0.f, 70.f)) : 0)));
    if (type == SiteType::Grocery) s.waterStock = 900 + static_cast<int>(w.rnd(0.f, 2800.f));
    else if (type == SiteType::Convenience || type == SiteType::GasStation)
        s.waterStock = 120 + static_cast<int>(w.rnd(0.f, 580.f));
    else if (type == SiteType::Restaurant || type == SiteType::Motel || type == SiteType::FoodWarehouse)
        s.waterStock = 180 + static_cast<int>(w.rnd(0.f, 620.f));
    else if (type == SiteType::Hospital) s.waterStock = 6000;
    else if (type == SiteType::Clinic || type == SiteType::School)
        s.waterStock = 1400 + static_cast<int>(w.rnd(0.f, 900.f));
    else if (type == SiteType::Police || type == SiteType::Fire || type == SiteType::Utility)
        s.waterStock = 800 + static_cast<int>(w.rnd(0.f, 700.f));
    s.fuelStock = type == SiteType::GasStation ? 1500 :
        (type == SiteType::Farm || type == SiteType::AutoRepair ? 200 : 0);
    s.toolStock = type == SiteType::Hardware || type == SiteType::FeedStore ||
                  type == SiteType::AutoRepair || type == SiteType::FarmSupply ||
                  type == SiteType::Lumberyard ? 120 + static_cast<int>(w.rnd(0.f, 380.f)) : 0;
    s.seedStock = type == SiteType::FarmSupply ? 20000 : 0;
    s.feedStock = type == SiteType::FeedStore ? 50000 : 0;
    s.weaponStock = type == SiteType::Police ? 20 + static_cast<int>(w.rnd(0.f, 35.f)) :
        (type == SiteType::GunStore ? 12 + static_cast<int>(w.rnd(0.f, 45.f)) : 0);
    s.ammunitionStock = type == SiteType::Police ? 1800 + static_cast<int>(w.rnd(0.f, 6200.f)) :
        (type == SiteType::GunStore ? 800 + static_cast<int>(w.rnd(0.f, 4200.f)) : 0);
    s.meleeStock = type == SiteType::Hardware ? 10 + static_cast<int>(w.rnd(0.f, 25.f)) :
        (type == SiteType::Lumberyard ? 8 + static_cast<int>(w.rnd(0.f, 20.f)) :
        (type == SiteType::FarmSupply ? 8 + static_cast<int>(w.rnd(0.f, 20.f)) :
        (type == SiteType::GunStore ? 6 + static_cast<int>(w.rnd(0.f, 12.f)) :
        (type == SiteType::Police ? 4 + static_cast<int>(w.rnd(0.f, 8.f)) : 0))));
    s.buildingMaterialStock = type == SiteType::Lumberyard ? 1200 + static_cast<int>(w.rnd(0.f, 4800.f)) :
        ((type == SiteType::Hardware || type == SiteType::Warehouse || type == SiteType::Factory)
            ? 100 + static_cast<int>(w.rnd(0.f, 900.f)) : 0);
    w.loot.push_back(std::move(s));
    w.loot.back().entity = w.registerEntity(EntityKind::Site, w.loot.size() - 1);
    return static_cast<int>(w.loot.size()) - 1;
}

Occupation occupationForSite(SiteType t) {
    switch (t) {
    case SiteType::Hospital: case SiteType::Clinic: case SiteType::Pharmacy: return Occupation::Healthcare;
    case SiteType::School: return Occupation::Education;
    case SiteType::Grocery: case SiteType::Convenience: case SiteType::Hardware:
    case SiteType::GasStation: case SiteType::GunStore: return Occupation::Retail;
    case SiteType::Restaurant: return Occupation::FoodService;
    case SiteType::FoodProcessor: return Occupation::FoodProcessing;
    case SiteType::FoodWarehouse: return Occupation::Transportation;
    case SiteType::Farm: return Occupation::Agriculture;
    case SiteType::PoultryFarm: case SiteType::FeedStore: case SiteType::FarmSupply:
    case SiteType::VeterinaryClinic: return Occupation::AnimalCare;
    case SiteType::Warehouse: return Occupation::Transportation;
    case SiteType::Factory: return Occupation::Manufacturing;
    case SiteType::Police: case SiteType::Fire: return Occupation::PublicSafety;
    case SiteType::Utility: return Occupation::Utilities;
    case SiteType::AutoRepair: return Occupation::Repair;
    case SiteType::Lumberyard: return Occupation::Construction;
    case SiteType::Motel: return Occupation::Hospitality;
    case SiteType::Government: return Occupation::Government;
    default: return Occupation::Office;
    }
}

void assignSkills(World& w, Survivor& s) {
    for (float& skill : s.skills) skill = w.rnd(0.f, 0.22f);
    auto raise = [&](Skill k, float low, float high) {
        s.skills[static_cast<int>(k)] = std::max(s.skills[static_cast<int>(k)], w.rnd(low, high));
    };
    switch (s.occupation) {
    case Occupation::Healthcare: raise(Skill::Medical, .38f, .92f); raise(Skill::Awareness, .35f, .8f); break;
    case Occupation::Agriculture: raise(Skill::Farming, .35f, .9f); raise(Skill::AnimalCare, .2f, .72f); break;
    case Occupation::AnimalCare: raise(Skill::AnimalCare, .35f, .9f); raise(Skill::Driving, .2f, .75f); break;
    case Occupation::Construction: raise(Skill::Construction, .35f, .9f); raise(Skill::Mechanical, .2f, .75f); break;
    case Occupation::Manufacturing: case Occupation::FoodProcessing: raise(Skill::Mechanical, .25f, .82f); raise(Skill::Cooking, .15f, .65f); break;
    case Occupation::Transportation: raise(Skill::Driving, .4f, .95f); raise(Skill::Awareness, .25f, .8f); break;
    case Occupation::FoodService: raise(Skill::Cooking, .35f, .88f); raise(Skill::Negotiation, .15f, .65f); break;
    case Occupation::PublicSafety: raise(Skill::Security, .35f, .9f); raise(Skill::Medical, .08f, .55f); break;
    case Occupation::Repair: case Occupation::Utilities: raise(Skill::Mechanical, .35f, .9f); raise(Skill::Construction, .18f, .7f); break;
    case Occupation::Government: case Occupation::Education: raise(Skill::Leadership, .2f, .7f); raise(Skill::Negotiation, .15f, .7f); break;
    default: break;
    }
    if (s.age < 18) { s.skills[static_cast<int>(Skill::Leadership)] *= .6f; s.skills[static_cast<int>(Skill::Security)] *= .6f; }
    if (w.rnd01() < .035f) s.skills[static_cast<int>(Skill::Medical)] = std::max(s.skills[static_cast<int>(Skill::Medical)], w.rnd(.45f, .85f));
    if (w.rnd01() < .025f) s.skills[static_cast<int>(Skill::Mechanical)] = std::max(s.skills[static_cast<int>(Skill::Mechanical)], w.rnd(.4f, .8f));
}

void assignBackgroundOccupation(World& w, Survivor& s) {
    if (s.lifeStatus == LifeStatus::Student) {
        s.occupation = Occupation::Education;
        return;
    }
    if (s.lifeStatus == LifeStatus::Caregiver) {
        s.occupation = Occupation::HomeCare;
        return;
    }
    const float roleWeights[N_OCCUPATIONS] = {
        0.f, .09f, .05f, .12f, .07f, .05f, .08f, .07f, .08f, .08f,
        .03f, .04f, .03f, .11f, .05f, .06f, .05f, .04f
    };
    s.occupation = static_cast<Occupation>(weightedChoice(w, roleWeights, N_OCCUPATIONS));
    if (s.occupation == Occupation::None) s.occupation = Occupation::Office;
}
}

World makeCountyWorld(unsigned seed, int population, GroundZeroOrigin origin, int indexCases,
                      bool outbreakEnabled, std::uint64_t outbreakDelaySeconds, bool supplyEnabled) {
    // With a delay the county is generated with no infection at all and the
    // index cases are seeded later by seedDelayedOutbreak().
    const bool delayOutbreak = outbreakEnabled && outbreakDelaySeconds > 0;
    if (delayOutbreak) outbreakEnabled = false;
    World w;
    w.seed = seed;
    w.rng.seed(seed);
    w.countyScenario = true;
    w.startingPopulation = static_cast<std::uint64_t>(std::max(0, population));

    const float densityShares[] = {0.226f, 0.037f, 0.032f, 0.020f, 0.012f, 0.008f, 0.005f, 0.660f};
    int regionCounts[8]{};
    int assigned = 0;
    for (int r = 0; r < 7; ++r) { regionCounts[r] = static_cast<int>(std::round(population * densityShares[r])); assigned += regionCounts[r]; }
    regionCounts[7] = std::max(0, population - assigned);

    for (int r = 0; r < 7; ++r) w.communities.push_back({REGIONS[r].name, point(REGIONS[r].x, REGIONS[r].y), regionCounts[r], REGIONS[r].radius});
    w.communities.push_back({"Rural Newton County", point(.46f, .47f), regionCounts[7], 0.f});

    // Schematic primary/county corridors. Each road edge references shared
    // graph nodes; local streets then connect to the corridor at each town
    // center. Geometry is local metric data, ready for a native renderer and
    // later route finding, but the alignment is not surveyed GIS data.
    const Vec n = point(.50f, .50f), sen = point(.17f, .27f), gra = point(.66f, .74f);
    const Vec goo = point(.20f, .77f), dia = point(.79f, .67f), fai = point(.69f, .39f), ste = point(.88f, .29f);
    const Vec north = point(.51f, .91f), south = point(.47f, .08f), west = point(.06f, .49f), east = point(.95f, .51f);
    RoadNodeIndex roadNodeIndex;
    addRoadPolyline(w, roadNodeIndex, {sen, point(.29f, .35f), point(.41f, .43f), n}, 0, true, "Primary corridor: Seneca-Neosho");
    addRoadPolyline(w, roadNodeIndex, {n, point(.57f, .59f), point(.62f, .67f), gra}, 0, true, "Primary corridor: Neosho-Granby");
    addRoadPolyline(w, roadNodeIndex, {n, point(.42f, .59f), point(.30f, .69f), goo}, 0, true, "Primary corridor: Neosho-Goodman");
    addRoadPolyline(w, roadNodeIndex, {n, point(.61f, .56f), dia}, 0, true, "Primary corridor: Neosho-Diamond");
    addRoadPolyline(w, roadNodeIndex, {n, point(.60f, .46f), fai}, 0, true, "Primary corridor: Neosho-Fairview");
    addRoadPolyline(w, roadNodeIndex, {fai, point(.77f, .34f), ste}, 1, true, "County corridor: Fairview-Stella");
    addRoadPolyline(w, roadNodeIndex, {gra, point(.73f, .72f), dia}, 1, true, "County corridor: Granby-Diamond");
    addRoadPolyline(w, roadNodeIndex, {west, point(.12f, .41f), sen}, 1, true, "County road: west-Seneca");
    addRoadPolyline(w, roadNodeIndex, {west, point(.11f, .63f), goo}, 1, true, "County road: west-Goodman");
    addRoadPolyline(w, roadNodeIndex, {north, point(.58f, .85f), gra}, 1, true, "County road: north-Granby");
    addRoadPolyline(w, roadNodeIndex, {north, point(.70f, .90f), east}, 2, false, "Rural gravel road: north-east");
    addRoadPolyline(w, roadNodeIndex, {east, point(.91f, .40f), ste}, 1, true, "County road: east-Stella");
    addRoadPolyline(w, roadNodeIndex, {south, point(.34f, .70f), goo}, 1, true, "County road: south-Goodman");
    addRoadPolyline(w, roadNodeIndex, {south, point(.49f, .28f), n}, 2, false, "Rural gravel road: south-Neosho");
    addRoadPolyline(w, roadNodeIndex, {west, point(.08f, .28f), south}, 2, false, "Rural gravel road: west-south");
    addRoadPolyline(w, roadNodeIndex, {east, point(.77f, .31f), south}, 2, false, "Rural gravel road: east-south");
    addRuralRoadGrid(w, roadNodeIndex, n);

    for (int r = 0; r < 7; ++r) {
        const float gridRadius = r == 0 ? 1450.f : std::max(300.f, REGIONS[r].radius * .78f);
        const float streetSpacing = r == 0 ? 350.f : std::max(170.f, REGIONS[r].radius * .34f);
        addTownStreetGrid(w, roadNodeIndex, point(REGIONS[r].x, REGIONS[r].y),
                          gridRadius, streetSpacing, REGIONS[r].name);
    }
    // Roads generated by separate corridor and town-grid passes can cross
    // without sharing endpoints. Split those crossings before attaching sites
    // or computing routes so a drawn intersection is a usable junction.
    planarizeRoadNetwork(w, roadNodeIndex);

    // Public institutions and county services anchor the settlement.
    const Vec hospitalPos = point(.53f, .51f); // fictional site on Neosho's eastern edge
    addSite(w, hospitalPos, SiteType::Hospital, "Fictional Neosho Regional Hospital (8 floors)", 18000, 900);
    addSite(w, {n.x + 450.f, n.y - 300.f}, SiteType::Clinic, "Community Clinic", 2400, 140);
    addSite(w, {n.x - 600.f, n.y + 350.f}, SiteType::School, "Neosho Schools", 4200, 520);
    addSite(w, point(.66f, .74f), SiteType::School, "Granby School", 1300, 160);
    addSite(w, point(.17f, .27f), SiteType::School, "Seneca School", 1400, 180);
    addSite(w, point(.48f, .52f), SiteType::Police, "County Sheriff", 150, 90);
    addSite(w, point(.52f, .48f), SiteType::Fire, "Neosho Fire Station", 80, 45);
    addSite(w, point(.22f, .53f), SiteType::Fire, "Rural Fire Station", 80, 30);
    addSite(w, point(.53f, .48f), SiteType::Government, "County Services", 300, 100);
    const int waterWorks = addSite(w, point(.55f, .47f), SiteType::Utility,
                                  "Water and Power Works", 250, 110);
    w.loot[waterWorks].waterStock = std::max(1800, population * 6); // two-day municipal reserve
    addSite(w, point(.50f, .49f), SiteType::FarmSupply,
            "Newton County Farm Cooperative", 0, 80);
    addSite(w, point(.17f, .27f), SiteType::FeedStore,
            "Seneca Feed Store", 0, 36);
    addSite(w, point(.66f, .74f), SiteType::FeedStore,
            "Granby Feed Mill", 0, 42);

    const int businessCount = population > 0
        ? std::max(10, static_cast<int>(std::round(DEFAULT_BUSINESS_SITES * population / 50000.f)))
        : 0;
    const float businessWeights[N_SITE_TYPES] = {
        0.f, .075f, .145f, .125f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f,
        0.f, .025f, .055f, .045f, .045f, .10f, 0.f, 0.f, .075f, .05f,
        .05f, .035f, .04f, .015f, .025f, .02f, .01f, .03f, .02f, .025f, 0.f};
    for (int b = 0; b < businessCount; ++b) {
        const int region = w.rnd01() < .72f ? weightedChoice(w, densityShares, 7) : 7;
        const SiteType type = static_cast<SiteType>(weightedChoice(w, businessWeights, N_SITE_TYPES));
        Vec pos = region == 7 ? point(w.rnd(.08f, .94f), w.rnd(.08f, .94f)) : inRegion(w, region);
        int capacity = 4 + static_cast<int>(std::pow(w.rnd01(), 2.3f) * 120.f);
        int stock = 0;
        if (type == SiteType::Grocery) stock = 12000 + static_cast<int>(w.rnd(0.f, 18000.f));
        else if (type == SiteType::Convenience || type == SiteType::Restaurant || type == SiteType::Motel)
            stock = 500 + static_cast<int>(w.rnd(0.f, 1800.f));
        else if (type == SiteType::FoodProcessor)
            stock = 2000 + static_cast<int>(w.rnd(0.f, 8000.f));
        else if (type == SiteType::FoodWarehouse)
            stock = 8000 + static_cast<int>(w.rnd(0.f, 22000.f));
        addSite(w, pos, type, std::string(SITE_TYPE_NAME[static_cast<int>(type)]) + " " + std::to_string(b + 1), stock, capacity);
    }

    const int farmCount = population > 0
        ? std::max(1, static_cast<int>(std::round(DEFAULT_FARMS * population / 50000.f)))
        : 0;
    std::vector<int> farmSites;
    for (int f = 0; f < farmCount; ++f) {
        const bool poultry = w.rnd01() < .09f;
        const int region = w.rnd01() < .80f ? 7 : weightedChoice(w, densityShares, 7);
        const Vec farmPosition = inRegion(w, region);
        int id = addSite(w, farmPosition, poultry ? SiteType::PoultryFarm : SiteType::Farm,
                         poultry ? "Poultry operation " + std::to_string(f + 1) : "Farm " + std::to_string(f + 1),
                         poultry ? 1500 : 250, 1 + static_cast<int>(w.rnd(0.f, 7.f)));
        Loot& farm = w.loot[id];
        farm.livestock = poultry ? 100 + static_cast<int>(w.rnd(0.f, 2400.f)) : 5 + static_cast<int>(w.rnd(0.f, 180.f));
        farm.waterStock = (poultry ? 1800 : 420) + static_cast<int>(w.rnd(0.f, poultry ? 5200.f : 1500.f));
        // Meal portions per full worker shift. This is potential output from
        // an active farm worker, not a free daily stock refill. Initial seeds
        // and poultry feed are finite working inventories sized for a bounded
        // number of fully staffed shifts.
        farm.dailyFoodProduction = poultry ? w.rnd(18.f, 52.f) : w.rnd(35.f, 90.f);
        const float stockedShiftOutput = farm.dailyFoodProduction * 1.30f * FARM_STARTING_INPUT_SHIFTS;
        if (poultry)
            farm.feedStock = static_cast<int>(std::ceil(stockedShiftOutput * POULTRY_FEED_UNITS_PER_MEAL));
        else
            farm.seedStock = static_cast<int>(std::ceil(stockedShiftOutput / FARM_SEED_MEALS_PER_UNIT));
        farmSites.push_back(id);
    }

    // County-scale water access includes small community wells and springs in
    // the named towns plus distributed rural sources. Their recharge is a
    // renewable flow with a local storage buffer; it is not a free county-wide
    // tap, so people still need to know a location and travel there.
    const int waterSourceCount = population > 0
        ? std::max(12, static_cast<int>(std::round(40.f * population / 50000.f)))
        : 0;
    const int totalDailyWaterRecharge = population > 0
        ? static_cast<int>((static_cast<std::int64_t>(population) *
                            static_cast<std::int64_t>(WATER_UNITS_PER_DAY) * 11) / 10)
        : 0;
    for (int i = 0; i < waterSourceCount; ++i) {
        const Vec sourcePos = i < 7
            ? inRegion(w, i)
            : point(w.rnd(.06f, .94f), w.rnd(.06f, .94f));
        const int dailyRecharge = totalDailyWaterRecharge / waterSourceCount +
            (i < totalDailyWaterRecharge % waterSourceCount ? 1 : 0);
        const int sourceId = addSite(w, sourcePos, SiteType::WaterSource,
            "Community spring or well " + std::to_string(i + 1), 0, 24);
        Loot& source = w.loot[sourceId];
        source.dailyWaterReplenishment = dailyRecharge;
        source.waterCapacity = dailyRecharge * 2;
        source.waterStock = dailyRecharge;
    }

    // Residents know the nearby grocery, convenience, and food-service sites
    // around their home. Locations are local knowledge; per-person stale
    // estimates of site stock are a later information-model improvement.
    std::vector<int> foodSites;
    std::vector<int> waterSites;
    for (int i = 0; i < static_cast<int>(w.loot.size()); ++i) {
        const SiteType type = w.loot[i].type;
        if (w.loot[i].stock > 0 &&
            (type == SiteType::Grocery || type == SiteType::Convenience ||
             type == SiteType::Restaurant || type == SiteType::Motel ||
             type == SiteType::Farm || type == SiteType::PoultryFarm ||
             type == SiteType::FoodProcessor || type == SiteType::FoodWarehouse))
            foodSites.push_back(i);
        // Household locations are private and stay out of county-level water
        // knowledge. Public services, farms, and businesses are navigable
        // local sources; their actual stocks remain finite and shared.
        if (type != SiteType::Home && w.loot[i].waterStock > 0)
            waterSites.push_back(i);
    }

    // Seed nearby service knowledge at the community scale. The simulation
    // reads live shared stock at known sites; it does not yet model stale
    // rumors or uncertainty about inventory levels.
    std::array<int, 8> regionalWeaponSite{};
    std::array<int, 8> regionalMedicalSite{};
    std::array<int, 8> regionalToolSite{};
    std::array<int, 8> regionalWaterSite{};
    regionalWeaponSite.fill(-1);
    regionalMedicalSite.fill(-1);
    regionalToolSite.fill(-1);
    regionalWaterSite.fill(-1);
    for (int region = 0; region < 8; ++region) {
        const Vec center = region < 7 ? point(REGIONS[region].x, REGIONS[region].y) : point(.46f, .47f);
        float weaponDistance = 1e30f, medicalDistance = 1e30f, toolDistance = 1e30f, waterDistance = 1e30f;
        for (int i = 0; i < static_cast<int>(w.loot.size()); ++i) {
            const Loot& site = w.loot[i];
            const float d2 = dist2(center, site.pos);
            if ((site.weaponStock > 0 || site.ammunitionStock > 0) && d2 < weaponDistance) {
                regionalWeaponSite[region] = i;
                weaponDistance = d2;
            }
            if (site.medicalStock > 0 && d2 < medicalDistance) {
                regionalMedicalSite[region] = i;
                medicalDistance = d2;
            }
            if ((site.toolStock > 0 || site.buildingMaterialStock > 0) && d2 < toolDistance) {
                regionalToolSite[region] = i;
                toolDistance = d2;
            }
            if (site.waterStock > 0 && d2 < waterDistance) {
                regionalWaterSite[region] = i;
                waterDistance = d2;
            }
        }
    }

    const float householdSizes[] = {.28f, .34f, .16f, .12f, .07f, .03f};
    int personId = 0;
    for (int r = 0; r < 8; ++r) {
        int remaining = regionCounts[r];
        while (remaining > 0) {
            int size = 1 + weightedChoice(w, householdSizes, 6);
            size = std::min(size, remaining);
            Vec homePos = r == 7 ? point(w.rnd(.05f, .95f), w.rnd(.05f, .95f)) : inRegion(w, r);
            const bool prepper = w.rnd01() < .02f;
            const int food = prepper ? 180 + static_cast<int>(w.rnd(0.f, 900.f)) : 12 + static_cast<int>(w.rnd(0.f, 55.f));
            int homeSite = addSite(w, homePos, SiteType::Home, "Household " + std::to_string(w.households.size() + 1), food, size);
            w.loot[homeSite].waterStock = size * (prepper
                ? 90 + static_cast<int>(w.rnd(0.f, 120.f))
                : 18 + static_cast<int>(w.rnd(0.f, 12.f)));
            w.households.push_back({static_cast<int>(w.households.size()), homeSite, {}, prepper});
            w.loot[homeSite].householdId = static_cast<int>(w.households.size()) - 1;
            for (int m = 0; m < size; ++m) {
                Survivor s;
                s.id = static_cast<std::uint32_t>(personId++);
                s.entity = w.registerEntity(EntityKind::Survivor, w.sv.size());
                s.householdId = static_cast<int>(w.households.size()) - 1;
                s.homeSite = homeSite;
                s.pos = homePos;
                s.buildingSite = homeSite;
                s.t = {w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01()};
                s.heading = w.rnd(0.f, 6.28f);
                // Start from the assigned home/work location. The first AI
                // decision is staggered by up to five minutes; starting in
                // Explore would apply a long blind movement interval before
                // the person has formed a goal and strand them far from food.
                s.cur = Action::Rest;
                s.nutritionReserveDays = w.rnd(BODY_RESERVE_MIN_DAYS, BODY_RESERVE_MAX_DAYS);
                s.hydrationReserveDays = w.rnd(WATER_RESERVE_MIN_DAYS, WATER_RESERVE_MAX_DAYS);
                s.n.thirst = w.rnd(.03f, .16f);
                s.food = 0;
                s.age = static_cast<std::uint8_t>(w.rnd01() < .225f ? w.rnd(1.f, 18.f) : (w.rnd01() < .78f ? w.rnd(18.f, 65.f) : w.rnd(65.f, 91.f)));
                if (s.age < 18) s.lifeStatus = LifeStatus::Student;
                else if (s.age >= 65) s.lifeStatus = LifeStatus::Retired;
                else {
                    const float statuses[] = {.0f, .0f, .15f, .25f, .40f, .20f};
                    s.lifeStatus = static_cast<LifeStatus>(weightedChoice(w, statuses, 6));
                }
                assignBackgroundOccupation(w, s);
                s.shiftStartHour = static_cast<std::uint8_t>(6 + w.rnd(0.f, 5.f));
                s.shiftEndHour = static_cast<std::uint8_t>((s.shiftStartHour + 8 + static_cast<int>(w.rnd(0.f, 3.f))) % 24);
                s.nightShift = s.shiftStartHour >= 14;
                s.knownLoot.push_back(homeSite);
                // People generally know several stores and food services in
                // their local area before the outbreak. A two-site limit left
                // public stock stranded after those locations emptied.
                constexpr float FOOD_LOCATION_KNOWLEDGE_RADIUS_M = 15000.f;
                std::array<int, 6> nearestFoodSites{};
                nearestFoodSites.fill(-1);
                std::array<float, 6> nearestFoodDistances{};
                nearestFoodDistances.fill(1e30f);
                for (int site : foodSites) {
                    const float d2 = dist2(s.pos, w.loot[site].pos);
                    if (d2 > FOOD_LOCATION_KNOWLEDGE_RADIUS_M * FOOD_LOCATION_KNOWLEDGE_RADIUS_M)
                        continue;
                    for (std::size_t rank = 0; rank < nearestFoodSites.size(); ++rank) {
                        if (d2 >= nearestFoodDistances[rank]) continue;
                        for (std::size_t move = nearestFoodSites.size() - 1; move > rank; --move) {
                            nearestFoodSites[move] = nearestFoodSites[move - 1];
                            nearestFoodDistances[move] = nearestFoodDistances[move - 1];
                        }
                        nearestFoodSites[rank] = site;
                        nearestFoodDistances[rank] = d2;
                        break;
                    }
                }
                for (const int site : nearestFoodSites) {
                    if (site >= 0 && std::find(s.knownLoot.begin(), s.knownLoot.end(), site) == s.knownLoot.end())
                        s.knownLoot.push_back(site);
                    if (site >= 0 && w.loot[site].type != SiteType::Home)
                        s.learnFoodSite(site);
                }
                // Residents know several nearby water locations, not only one
                // regional facility that can be exhausted while backups remain.
                // This stores place knowledge, not an unlimited water supply.
                std::array<int, 5> nearestWaterSites{};
                nearestWaterSites.fill(-1);
                std::array<float, 5> nearestWaterDistances{};
                nearestWaterDistances.fill(1e30f);
                constexpr float WATER_LOCATION_KNOWLEDGE_RADIUS_M = 15000.f;
                for (const int site : waterSites) {
                    const float d2 = dist2(s.pos, w.loot[site].pos);
                    if (d2 > WATER_LOCATION_KNOWLEDGE_RADIUS_M * WATER_LOCATION_KNOWLEDGE_RADIUS_M)
                        continue;
                    for (std::size_t rank = 0; rank < nearestWaterSites.size(); ++rank) {
                        if (d2 >= nearestWaterDistances[rank]) continue;
                        for (std::size_t move = nearestWaterSites.size() - 1; move > rank; --move) {
                            nearestWaterSites[move] = nearestWaterSites[move - 1];
                            nearestWaterDistances[move] = nearestWaterDistances[move - 1];
                        }
                        nearestWaterSites[rank] = site;
                        nearestWaterDistances[rank] = d2;
                        break;
                    }
                }
                for (const int site : nearestWaterSites) {
                    if (site >= 0 && std::find(s.knownLoot.begin(), s.knownLoot.end(), site) == s.knownLoot.end())
                        s.knownLoot.push_back(site);
                    if (site >= 0 && (w.loot[site].type == SiteType::WaterSource ||
                                      w.loot[site].type == SiteType::Utility))
                        s.learnWaterSite(site);
                }
                if (regionalWaterSite[r] >= 0 &&
                    (w.loot[regionalWaterSite[r]].type == SiteType::WaterSource ||
                     w.loot[regionalWaterSite[r]].type == SiteType::Utility))
                    s.learnWaterSite(regionalWaterSite[r]);
                const int localResources[] = {regionalWeaponSite[r], regionalMedicalSite[r],
                                              regionalToolSite[r], regionalWaterSite[r]};
                for (int site : localResources) {
                    if (site >= 0 && dist2(s.pos, w.loot[site].pos) <= 100000000.f &&
                        std::find(s.knownLoot.begin(), s.knownLoot.end(), site) == s.knownLoot.end())
                        s.knownLoot.push_back(site);
                }
                assignSkills(w, s);
                w.households.back().members.push_back(static_cast<int>(w.sv.size()));
                w.sv.push_back(std::move(s));
            }
            remaining -= size;
        }
    }

    // Build typed household ties from each household's actual age profile.
    // Edges remain sparse and directional: each person owns their own trust,
    // familiarity, and obligation toward the other person.
    for (const Household& household : w.households) {
        if (household.members.empty()) continue;
        std::vector<int> adults, children;
        for (int member : household.members) {
            (w.sv[member].age >= 18 ? adults : children).push_back(member);
        }
        auto oldestFirst = [&](int a, int b) { return w.sv[a].age > w.sv[b].age; };
        std::stable_sort(adults.begin(), adults.end(), oldestFirst);
        std::stable_sort(children.begin(), children.end(), oldestFirst);
        const int head = adults.empty() ? children.front() : adults.front();
        w.households[household.id].headMember = head;
        w.sv[head].householdRoles |= HouseholdRoleHead;
        if (household.members.size() == 1) w.sv[head].householdRoles |= HouseholdRoleSingle;

        auto tie = [&](int first, int second, std::uint16_t firstRole,
                       std::uint16_t secondRole, float strength, float trust) {
            const std::uint16_t family = static_cast<std::uint16_t>(RelationshipFamily);
            w.sv[first].establishRelationship(w.sv[second].entity, strength, trust,
                                               static_cast<std::uint16_t>(family | firstRole));
            w.sv[second].establishRelationship(w.sv[first].entity, strength, trust,
                                                static_cast<std::uint16_t>(family | secondRole));
        };

        int partner = -1;
        int closestAgeGap = 1000;
        for (int adult : adults) {
            if (adult == head) continue;
            const int ageGap = std::abs(static_cast<int>(w.sv[adult].age) -
                                        static_cast<int>(w.sv[head].age));
            if (ageGap < closestAgeGap) { closestAgeGap = ageGap; partner = adult; }
        }
        const bool likelyPartner = partner >= 0 && closestAgeGap <= 15 &&
            (children.empty() ? w.rnd01() < .62f : w.rnd01() < .78f);
        if (likelyPartner) {
            w.sv[head].householdRoles |= HouseholdRolePartner;
            w.sv[partner].householdRoles |= HouseholdRolePartner;
            tie(head, partner, RelationshipPartner, RelationshipPartner,
                w.rnd(.68f, .94f), w.rnd(.70f, .96f));
        }

        for (size_t a = 0; a < children.size(); ++a) {
            const int child = children[a];
            w.sv[child].householdRoles |= HouseholdRoleChild;
            for (size_t b = a + 1; b < children.size(); ++b) {
                const int sibling = children[b];
                w.sv[sibling].householdRoles |= HouseholdRoleChild | HouseholdRoleSibling;
                w.sv[child].householdRoles |= HouseholdRoleSibling;
                tie(child, sibling, RelationshipSibling, RelationshipSibling,
                    w.rnd(.55f, .88f), w.rnd(.58f, .92f));
            }

            int guardian = -1;
            int nearestEligibleGap = 1000;
            for (int adult : adults) {
                const int ageGap = static_cast<int>(w.sv[adult].age) -
                                   static_cast<int>(w.sv[child].age);
                if (ageGap >= 16 && ageGap < nearestEligibleGap) {
                    guardian = adult;
                    nearestEligibleGap = ageGap;
                }
            }
            if (guardian >= 0) {
                w.sv[guardian].householdRoles |= HouseholdRoleParent;
                tie(guardian, child, RelationshipParent, RelationshipChild,
                    w.rnd(.68f, .94f), w.rnd(.70f, .97f));
                if (likelyPartner && partner != guardian &&
                    static_cast<int>(w.sv[partner].age) - static_cast<int>(w.sv[child].age) >= 16) {
                    w.sv[partner].householdRoles |= HouseholdRoleParent;
                    tie(partner, child, RelationshipParent, RelationshipChild,
                        w.rnd(.62f, .90f), w.rnd(.66f, .94f));
                }
            }
        }

        for (size_t a = 0; a < adults.size(); ++a) {
            const int first = adults[a];
            for (size_t b = a + 1; b < adults.size(); ++b) {
                const int second = adults[b];
                if (likelyPartner && ((first == head && second == partner) ||
                                      (first == partner && second == head))) continue;
                const int ageGap = std::abs(static_cast<int>(w.sv[first].age) -
                                            static_cast<int>(w.sv[second].age));
                if (ageGap >= 18) {
                    const int older = w.sv[first].age > w.sv[second].age ? first : second;
                    const int younger = older == first ? second : first;
                    w.sv[older].householdRoles |= HouseholdRoleParent;
                    w.sv[younger].householdRoles |= HouseholdRoleChild;
                    tie(older, younger, RelationshipParent, RelationshipChild,
                        w.rnd(.42f, .76f), w.rnd(.48f, .82f));
                } else if (ageGap <= 14 && w.rnd01() < .58f) {
                    w.sv[first].householdRoles |= HouseholdRoleSibling;
                    w.sv[second].householdRoles |= HouseholdRoleSibling;
                    tie(first, second, RelationshipSibling, RelationshipSibling,
                        w.rnd(.42f, .76f), w.rnd(.45f, .82f));
                } else {
                    w.sv[first].householdRoles |= HouseholdRoleRoommate;
                    w.sv[second].householdRoles |= HouseholdRoleRoommate;
                    w.sv[first].establishRelationship(w.sv[second].entity,
                        w.rnd(.10f, .32f), w.rnd(.25f, .62f), RelationshipRoommate);
                    w.sv[second].establishRelationship(w.sv[first].entity,
                        w.rnd(.10f, .32f), w.rnd(.25f, .62f), RelationshipRoommate);
                }
            }
        }

        for (int child : children) {
            for (int adult : adults) {
                const Bond* existing = w.sv[child].findBond(w.sv[adult].entity);
                if (existing) continue;
                const int ageGap = static_cast<int>(w.sv[adult].age) -
                                   static_cast<int>(w.sv[child].age);
                if (ageGap >= 16) {
                    w.sv[adult].householdRoles |= HouseholdRoleRelative;
                    w.sv[child].householdRoles |= HouseholdRoleRelative;
                    tie(adult, child, RelationshipRelative, RelationshipRelative,
                        w.rnd(.38f, .70f), w.rnd(.42f, .78f));
                } else {
                    w.sv[adult].householdRoles |= HouseholdRoleSibling;
                    w.sv[child].householdRoles |= HouseholdRoleSibling;
                    tie(adult, child, RelationshipSibling, RelationshipSibling,
                        w.rnd(.48f, .80f), w.rnd(.50f, .84f));
                }
            }
        }
    }

    // Match paid jobs to the county's employment scale. Staff farms as part of
    // the workforce so the production system has real individual workers.
    int jobCount = std::min(population, static_cast<int>(std::round(population * (22540.f / 62263.f))));
    std::vector<int> candidates;
    candidates.reserve(w.sv.size());
    for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) if (w.sv[i].age >= 18 && w.sv[i].age < 70) candidates.push_back(i);
    std::shuffle(candidates.begin(), candidates.end(), w.rng);
    std::vector<int> employers;
    for (int i = 0; i < static_cast<int>(w.loot.size()); ++i) {
        if (w.loot[i].type != SiteType::Home && w.loot[i].type != SiteType::WaterSource &&
            w.loot[i].type != SiteType::Farm &&
            w.loot[i].type != SiteType::PoultryFarm && w.loot[i].type != SiteType::Park)
            employers.push_back(i);
    }
    const int staffed = std::min(jobCount, static_cast<int>(candidates.size()));
    const int farmJobs = static_cast<int>(std::round(staffed * .055f));
    for (int nWorker = 0; nWorker < staffed; ++nWorker) {
        Survivor& s = w.sv[candidates[nWorker]];
        s.lifeStatus = LifeStatus::Employed;
        int siteId = -1;
        if (nWorker < farmJobs && !farmSites.empty()) {
            const Vec homePos = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size())
                ? w.loot[s.homeSite].pos : s.pos;
            float nearestFarmDistance = 1e30f;
            for (const int farmSite : farmSites) {
                const Loot& farm = w.loot[farmSite];
                if (farm.employees >= farm.capacity) continue;
                const float distance = dist2(homePos, farm.pos);
                if (distance < nearestFarmDistance) {
                    nearestFarmDistance = distance;
                    siteId = farmSite;
                }
            }
            if (siteId < 0) {
                for (const int farmSite : farmSites) {
                    const float distance = dist2(homePos, w.loot[farmSite].pos);
                    if (distance < nearestFarmDistance) {
                        nearestFarmDistance = distance;
                        siteId = farmSite;
                    }
                }
            }
            s.occupation = w.loot[siteId].type == SiteType::PoultryFarm ? Occupation::AnimalCare : Occupation::Agriculture;
        } else if (!employers.empty()) {
            // Match workers to a nearby business so ordinary work schedules
            // are physically reachable on foot. Random county-wide assignment
            // created long cross-county commutes that consumed most shifts.
            const Vec homePos = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size())
                ? w.loot[s.homeSite].pos : s.pos;
            float nearestAvailableDistance = std::numeric_limits<float>::max();
            for (const int candidate : employers) {
                const Loot& employer = w.loot[candidate];
                if (employer.employees >= employer.capacity) continue;
                const float distance = dist2(homePos, employer.pos);
                if (distance < nearestAvailableDistance) {
                    nearestAvailableDistance = distance;
                    siteId = candidate;
                }
            }
            // If local synthetic capacity is exhausted, preserve a valid job
            // assignment by choosing the closest employer even when overfilled.
            if (siteId < 0) {
                float nearestDistance = std::numeric_limits<float>::max();
                for (const int candidate : employers) {
                    const float distance = dist2(homePos, w.loot[candidate].pos);
                    if (distance < nearestDistance) {
                        nearestDistance = distance;
                        siteId = candidate;
                    }
                }
            }
            s.occupation = occupationForSite(w.loot[siteId].type);
        }
        if (siteId < 0) { s.lifeStatus = LifeStatus::Unemployed; continue; }
        s.workSite = siteId;
        ++w.loot[siteId].employees;
        if (w.loot[siteId].floorCount > 1)
            s.workFloor = static_cast<std::uint8_t>(w.rnd(0.f, static_cast<float>(w.loot[siteId].floorCount) - .01f));
        s.knownLoot.push_back(siteId);
        if (w.loot[siteId].type == SiteType::Farm ||
            w.loot[siteId].type == SiteType::PoultryFarm) {
            const SiteType supplierType = w.loot[siteId].type == SiteType::Farm
                ? SiteType::FarmSupply : SiteType::FeedStore;
            int nearestSupplier = -1, secondNearestSupplier = -1;
            float nearestSupplierDistance = 1e30f, secondSupplierDistance = 1e30f;
            for (int candidate = 0; candidate < static_cast<int>(w.loot.size()); ++candidate) {
                if (w.loot[candidate].type != supplierType) continue;
                const float d2 = dist2(w.loot[siteId].pos, w.loot[candidate].pos);
                if (d2 < nearestSupplierDistance) {
                    secondNearestSupplier = nearestSupplier;
                    secondSupplierDistance = nearestSupplierDistance;
                    nearestSupplier = candidate;
                    nearestSupplierDistance = d2;
                } else if (d2 < secondSupplierDistance) {
                    secondNearestSupplier = candidate;
                    secondSupplierDistance = d2;
                }
            }
            for (const int supplier : {nearestSupplier, secondNearestSupplier})
                if (supplier >= 0 &&
                    std::find(s.knownLoot.begin(), s.knownLoot.end(), supplier) == s.knownLoot.end())
                    s.knownLoot.push_back(supplier);
        }
        assignSkills(w, s);
    }

    // Give every student a school destination as well as an occupation/role.
    // Students remain at home before the school day and commute when their
    // assigned start time arrives.
    std::vector<int> schools;
    for (int i = 0; i < static_cast<int>(w.loot.size()); ++i)
        if (w.loot[i].type == SiteType::School) schools.push_back(i);
    if (!schools.empty()) {
        for (Survivor& s : w.sv) {
            if (s.lifeStatus != LifeStatus::Student) continue;
            int nearest = schools.front();
            for (int school : schools)
                if (dist2(s.pos, w.loot[school].pos) < dist2(s.pos, w.loot[nearest].pos)) nearest = school;
            s.workSite = nearest;
            s.shiftStartHour = 8;
            s.shiftEndHour = 15;
            s.nightShift = false;
            if (std::find(s.knownLoot.begin(), s.knownLoot.end(), nearest) == s.knownLoot.end())
                s.knownLoot.push_back(nearest);
        }
    }

    // Start at 06:00 on day one. Choose the ground-zero person from the
    // scenario's eligible population using a seed-keyed draw, not the first
    // matching pool entry; otherwise every seed starts from a biased ID.
    w.simSeconds = 6 * SECONDS_PER_HOUR;
    int patient = -1, hospitalSite = -1;
    for (int i = 0; i < static_cast<int>(w.loot.size()); ++i)
        if (w.loot[i].type == SiteType::Hospital) { hospitalSite = i; break; }
    std::vector<int> patientCandidates;
    for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
        const Survivor& candidate = w.sv[i];
        if (!candidate.alive) continue;
        const bool eligible = origin == GroundZeroOrigin::Hospital
            ? candidate.workSite == hospitalSite
            : origin == GroundZeroOrigin::Workplace
                ? candidate.workSite >= 0
                : candidate.age >= 18;
        if (eligible) patientCandidates.push_back(i);
    }
    if (outbreakEnabled && patientCandidates.empty() && origin == GroundZeroOrigin::Hospital) {
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i)
            if (w.sv[i].alive && w.sv[i].occupation == Occupation::Healthcare)
                patientCandidates.push_back(i);
    }
    if (outbreakEnabled && patientCandidates.empty())
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i)
            if (w.sv[i].alive && w.sv[i].age >= 18) patientCandidates.push_back(i);
    if (outbreakEnabled && patientCandidates.empty() && !w.sv.empty()) patientCandidates.push_back(0);
    if (outbreakEnabled && !patientCandidates.empty()) {
        const float patientRoll = w.randomFor(static_cast<std::uint64_t>(origin), 0,
                                              0x47524f554e445a45ULL);
        const std::size_t chosen = std::min(patientCandidates.size() - 1,
            static_cast<std::size_t>(patientRoll * patientCandidates.size()));
        patient = patientCandidates[chosen];
    }
    if (outbreakEnabled && patient >= 0) {
        Survivor& s = w.sv[patient];
        w.patientZero = patient;
        s.indexCase = true;
        s.infection = Survivor::InfectionState::Incubating;
        s.biteSeverity = .75f;
        s.outbreakAwareness = .30f; // knows of a bite, but cannot know its full implications yet
        recordOutbreakEvidence(w, s, crisisEvidenceBit(CrisisEvidence::Bitten), s.entity);
        s.crisisState = crisisStateFor(s.outbreakAwareness);
        s.infectionSecondsRemaining = static_cast<std::uint64_t>(
            incubationHoursFromRoll(w.rnd01()) * SECONDS_PER_HOUR);
        s.infectionLastUpdateSeconds = w.simSeconds;
        s.infectionSymptomThresholdSeconds = s.infectionSecondsRemaining * 3 / 10;
        s.lastBiteSeconds = w.simSeconds;
        s.hidingWound = w.rnd01() < .7f;
        w.initialInfectionCount = 1;
        w.infections = 1;
        if (origin == GroundZeroOrigin::Hospital && hospitalSite >= 0) {
            if (s.lifeStatus == LifeStatus::Employed && s.workSite >= 0 && s.workSite < static_cast<int>(w.loot.size()))
                w.loot[s.workSite].employees = std::max(0, w.loot[s.workSite].employees - 1);
            s.workFloor = 3;
            s.inpatient = true;
            s.lifeStatus = LifeStatus::UnableToWork;
            s.workSite = -1;
            const int bedsPerFloor = std::max(1, (w.loot[hospitalSite].bedCount + w.loot[hospitalSite].floorCount - 1) /
                                                    w.loot[hospitalSite].floorCount);
            s.hospitalRoom = 3 * bedsPerFloor;
            s.hospitalFloor = 3;
            s.pos = hospitalBedPosition(w.loot[hospitalSite], s.hospitalRoom, s.hospitalFloor);
            s.buildingSite = hospitalSite;
            s.floor = s.hospitalFloor;
            s.skills[static_cast<int>(Skill::Medical)] = std::max(s.skills[static_cast<int>(Skill::Medical)], .45f);
            if (std::find(s.knownLoot.begin(), s.knownLoot.end(), hospitalSite) == s.knownLoot.end()) s.knownLoot.push_back(hospitalSite);
        } else if (origin == GroundZeroOrigin::Home) s.pos = w.loot[s.homeSite].pos;
        else if (origin == GroundZeroOrigin::Workplace && s.workSite >= 0) s.pos = w.loot[s.workSite].pos;
        else s.pos = {n.x + w.rnd(-60.f, 60.f), n.y + w.rnd(-60.f, 60.f)};
        s.infectionOriginPos = s.pos;
        w.recordEvent(World::EventKind::IndexCaseSeeded, {}, s.entity, s.pos, s.biteSeverity);
        ++w.crisisStateTransitions;
        w.recordEvent(World::EventKind::CrisisStateChanged, s.entity, {}, s.pos,
                      static_cast<float>(static_cast<std::uint8_t>(s.crisisState)));
    }

    const int targetIndexCases = !outbreakEnabled ? 0 :
        origin == GroundZeroOrigin::Hospital
            ? (indexCases > 0 ? std::clamp(indexCases, 1, 8) : 1 + static_cast<int>(seed % 8))
            : 1;

    // Populate the hospital with people from this county population, rather
    // than treating bed and staffing capacity as decorative metadata. Census
    // targets scale to the modeled population, with a small floor for useful
    // outbreak tests at reduced population sizes.
    if (hospitalSite >= 0 && population > 1) {
        Loot& hospital = w.loot[hospitalSite];
        const int staffTarget = std::min({hospital.capacity, population - (patient >= 0 ? 1 : 0),
            std::max(3, static_cast<int>(std::round(population * hospital.capacity / 50000.f)))});
        int staffCount = 0;
        for (const Survivor& s : w.sv)
            if (s.workSite == hospitalSite && s.alive) ++staffCount;

        // Keep existing hospital employees and add enough dedicated clinical
        // staff to meet the scaled target. Use adults first, preferring people
        // without another job so the rest of the local workforce remains intact.
        std::vector<int> staffCandidates;
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
            const Survivor& s = w.sv[i];
            if (i == patient || s.age < 18 || s.age >= 70 || s.workSite == hospitalSite) continue;
            if (s.workSite < 0) staffCandidates.push_back(i);
        }
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
            const Survivor& s = w.sv[i];
            if (i == patient || s.age < 18 || s.age >= 70 || s.workSite < 0 || s.workSite == hospitalSite) continue;
            staffCandidates.push_back(i);
        }
        std::stable_sort(staffCandidates.begin(), staffCandidates.end(), [&](int a, int b) {
            const bool aUnemployed = w.sv[a].workSite < 0;
            const bool bUnemployed = w.sv[b].workSite < 0;
            if (aUnemployed != bUnemployed) return aUnemployed;
            return dist2(w.sv[a].pos, hospital.pos) < dist2(w.sv[b].pos, hospital.pos);
        });

        int workerSlot = 0;
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i)
            if (w.sv[i].workSite == hospitalSite && w.sv[i].alive && i != patient) {
                Survivor& s = w.sv[i];
                const int slot = workerSlot++;
                const int shift = slot % 3;
                s.occupation = Occupation::Healthcare;
                s.shiftStartHour = static_cast<std::uint8_t>(6 + shift * 8);
                s.shiftEndHour = static_cast<std::uint8_t>((s.shiftStartHour + 8) % 24);
                s.nightShift = shift == 2;
                s.workFloor = static_cast<std::uint8_t>((3 + slot / 3) % hospital.floorCount);
                s.skills[static_cast<int>(Skill::Medical)] = std::max(s.skills[static_cast<int>(Skill::Medical)], .45f);
                if (std::find(s.knownLoot.begin(), s.knownLoot.end(), hospitalSite) == s.knownLoot.end())
                    s.knownLoot.push_back(hospitalSite);
                const bool onDutyAtStart = shift == 0;
                s.pos = onDutyAtStart ? hospitalStaffPosition(hospital, slot / hospital.floorCount, s.workFloor)
                                      : w.loot[s.homeSite].pos;
                s.buildingSite = onDutyAtStart ? hospitalSite : -1;
                s.floor = onDutyAtStart ? s.workFloor : 0;
            }

        for (int id : staffCandidates) {
            if (staffCount >= staffTarget) break;
            Survivor& s = w.sv[id];
            if (s.lifeStatus == LifeStatus::Employed && s.workSite >= 0 && s.workSite < static_cast<int>(w.loot.size()))
                w.loot[s.workSite].employees = std::max(0, w.loot[s.workSite].employees - 1);
            s.lifeStatus = LifeStatus::Employed;
            s.workSite = hospitalSite;
            s.occupation = Occupation::Healthcare;
            const int slot = workerSlot++;
            const int shift = slot % 3;
            s.shiftStartHour = static_cast<std::uint8_t>(6 + shift * 8);
            s.shiftEndHour = static_cast<std::uint8_t>((s.shiftStartHour + 8) % 24);
            s.nightShift = shift == 2;
            s.workFloor = static_cast<std::uint8_t>((3 + slot / 3) % hospital.floorCount);
            s.skills[static_cast<int>(Skill::Medical)] = std::max(s.skills[static_cast<int>(Skill::Medical)], .45f);
            if (std::find(s.knownLoot.begin(), s.knownLoot.end(), hospitalSite) == s.knownLoot.end())
                s.knownLoot.push_back(hospitalSite);
            ++hospital.employees;
            ++staffCount;
            if (shift == 0) {
                s.pos = hospitalStaffPosition(hospital, slot / hospital.floorCount, s.workFloor);
                s.buildingSite = hospitalSite;
                s.floor = s.workFloor;
            } else {
                    s.pos = w.loot[s.homeSite].pos;
                    s.buildingSite = s.homeSite;
                s.floor = 0;
            }
        }

        const int scaledBeds = static_cast<int>(std::round(hospital.bedCount * 0.90 * population / 50000.0));
        const int patientTarget = std::min({hospital.bedCount, population,
            std::max({3, scaledBeds, targetIndexCases})});
        int patientCount = patient >= 0 && w.sv[patient].inpatient ? 1 : 0;
        std::vector<int> inpatientCandidates;
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
            const Survivor& s = w.sv[i];
            if (i == patient || s.inpatient || s.workSite == hospitalSite) continue;
            inpatientCandidates.push_back(i);
        }
        std::stable_sort(inpatientCandidates.begin(), inpatientCandidates.end(), [&](int a, int b) {
            const auto patientPreference = [&](const Survivor& s) {
                return (s.age >= 65 ? 3 : s.age < 5 ? 2 : s.age < 18 ? 1 : 0) +
                       (s.lifeStatus == LifeStatus::Retired || s.lifeStatus == LifeStatus::UnableToWork ? 2 : 0);
            };
            return patientPreference(w.sv[a]) > patientPreference(w.sv[b]);
        });
        const int bedsPerFloor = std::max(1, (hospital.bedCount + hospital.floorCount - 1) / hospital.floorCount);
        const int floorOrder[] = {3, 0, 1, 2, 4, 5, 6, 7};
        std::vector<int> availableBeds;
        availableBeds.reserve(static_cast<size_t>(hospital.bedCount - patientCount));
        for (int row = 0; row < bedsPerFloor; ++row)
            for (int floor : floorOrder) {
                const int slot = floor * bedsPerFloor + row;
                if (slot < hospital.bedCount && !(patient >= 0 && w.sv[patient].hospitalRoom == slot))
                    availableBeds.push_back(slot);
            }
        size_t nextBed = 0;
        for (int id : inpatientCandidates) {
            if (patientCount >= patientTarget || nextBed >= availableBeds.size()) break;
            Survivor& s = w.sv[id];
            s.inpatient = true;
            s.hospitalRoom = availableBeds[nextBed++];
            s.pos = hospitalBedPosition(hospital, s.hospitalRoom, s.hospitalFloor);
            s.buildingSite = hospitalSite;
            s.floor = s.hospitalFloor;
            if (s.lifeStatus == LifeStatus::Employed && s.workSite >= 0 && s.workSite < static_cast<int>(w.loot.size()))
                w.loot[s.workSite].employees = std::max(0, w.loot[s.workSite].employees - 1);
            s.lifeStatus = LifeStatus::UnableToWork;
            s.workSite = -1;
            s.food = 0;
            if (std::find(s.knownLoot.begin(), s.knownLoot.end(), hospitalSite) == s.knownLoot.end())
                s.knownLoot.push_back(hospitalSite);
            ++patientCount;
        }
    }

    // Seed a sparse neighborhood graph from actual household locations. Each
    // household connects to at most two nearby households, avoiding an
    // all-pairs search or a dense social clique in town centers.
    constexpr float neighborRadiusM = 500.f;
    const int householdGridWidth = std::max(1, static_cast<int>(WORLD_WIDTH_M / neighborRadiusM) + 1);
    const int householdGridHeight = std::max(1, static_cast<int>(WORLD_HEIGHT_M / neighborRadiusM) + 1);
    std::vector<std::vector<int>> householdGrid(
        static_cast<std::size_t>(householdGridWidth) * householdGridHeight);
    const auto householdCell = [&](const Vec& position) {
        const int x = std::clamp(static_cast<int>(position.x / neighborRadiusM), 0, householdGridWidth - 1);
        const int y = std::clamp(static_cast<int>(position.y / neighborRadiusM), 0, householdGridHeight - 1);
        return std::pair<int, int>{x, y};
    };
    for (const Household& household : w.households) {
        if (household.siteId < 0 || household.siteId >= static_cast<int>(w.loot.size())) continue;
        const auto [x, y] = householdCell(w.loot[household.siteId].pos);
        householdGrid[static_cast<std::size_t>(y) * householdGridWidth + x].push_back(household.id);
    }
    struct NeighborCandidate { float distanceSquared; int firstHousehold; int secondHousehold; };
    std::vector<NeighborCandidate> neighborCandidates;
    for (const Household& household : w.households) {
        if (household.siteId < 0 || household.siteId >= static_cast<int>(w.loot.size())) continue;
        const auto [cellX, cellY] = householdCell(w.loot[household.siteId].pos);
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            const int x = cellX + dx, y = cellY + dy;
            if (x < 0 || x >= householdGridWidth || y < 0 || y >= householdGridHeight) continue;
            const auto& bucket = householdGrid[static_cast<std::size_t>(y) * householdGridWidth + x];
            for (const int otherId : bucket) {
                if (otherId <= household.id) continue;
                const Household& other = w.households[otherId];
                const float distanceSquared = dist2(w.loot[household.siteId].pos,
                                                    w.loot[other.siteId].pos);
                if (distanceSquared <= neighborRadiusM * neighborRadiusM)
                    neighborCandidates.push_back({distanceSquared, household.id, otherId});
            }
        }
    }
    std::sort(neighborCandidates.begin(), neighborCandidates.end(),
        [](const NeighborCandidate& a, const NeighborCandidate& b) {
            if (a.distanceSquared != b.distanceSquared) return a.distanceSquared < b.distanceSquared;
            if (a.firstHousehold != b.firstHousehold) return a.firstHousehold < b.firstHousehold;
            return a.secondHousehold < b.secondHousehold;
        });
    std::vector<std::uint8_t> neighborDegree(w.households.size(), 0);
    std::vector<std::uint8_t> extendedKinDegree(w.households.size(), 0);
    const std::uint16_t neighborFlags = static_cast<std::uint16_t>(
        RelationshipNeighbor | RelationshipAcquaintance);
    for (const NeighborCandidate& candidate : neighborCandidates) {
        if (neighborDegree[candidate.firstHousehold] >= 2 ||
            neighborDegree[candidate.secondHousehold] >= 2) continue;
        const Household& firstHousehold = w.households[candidate.firstHousehold];
        const Household& secondHousehold = w.households[candidate.secondHousehold];
        const int first = firstHousehold.headMember, second = secondHousehold.headMember;
        if (first < 0 || second < 0) continue;
        Survivor& a = w.sv[first];
        Survivor& b = w.sv[second];
        const float strengthA = .12f + .20f * w.randomFor(a.entity.value, b.entity.value, 0x4e454947485341ULL);
        const float strengthB = .12f + .20f * w.randomFor(b.entity.value, a.entity.value, 0x4e454947485342ULL);
        const float trustA = .34f + .30f * w.randomFor(a.entity.value, b.entity.value, 0x4e454947485441ULL);
        const float trustB = .34f + .30f * w.randomFor(b.entity.value, a.entity.value, 0x4e454947485442ULL);
        a.establishRelationship(b.entity, strengthA, trustA, neighborFlags);
        b.establishRelationship(a.entity, strengthB, trustB, neighborFlags);
        ++neighborDegree[candidate.firstHousehold];
        ++neighborDegree[candidate.secondHousehold];

        // Some nearby households are extended family, not merely neighbors.
        // Keep these links sparse and seed-keyed: a household can have one
        // nearby kin household, which lets family support and rumor travel
        // cross a home boundary without turning whole blocks into cliques.
        const bool eligibleForKin = extendedKinDegree[candidate.firstHousehold] == 0 &&
                                    extendedKinDegree[candidate.secondHousehold] == 0;
        const float kinRoll = w.randomFor(a.entity.value, b.entity.value,
                                          0x4558544b494e4c4bULL);
        if (eligibleForKin && kinRoll < .08f) {
            const std::uint16_t kinFlags = static_cast<std::uint16_t>(
                RelationshipFamily | RelationshipRelative | RelationshipExtendedKin |
                RelationshipAcquaintance);
            Bond& kinA = a.ensureBond(b.entity, kinFlags);
            Bond& kinB = b.ensureBond(a.entity, kinFlags);
            kinA.closeness = std::max(kinA.closeness,
                .46f + .20f * w.randomFor(a.entity.value, b.entity.value, 0x4b494e434c4f5341ULL));
            kinB.closeness = std::max(kinB.closeness,
                .46f + .20f * w.randomFor(b.entity.value, a.entity.value, 0x4b494e434c4f5342ULL));
            kinA.familiarity = std::max(kinA.familiarity, .42f);
            kinB.familiarity = std::max(kinB.familiarity, .42f);
            kinA.trust = std::max(kinA.trust,
                .68f + .20f * w.randomFor(a.entity.value, b.entity.value, 0x4b494e5452555354ULL));
            kinB.trust = std::max(kinB.trust,
                .68f + .20f * w.randomFor(b.entity.value, a.entity.value, 0x4b494e5452555355ULL));
            kinA.respect = std::max(kinA.respect, .52f);
            kinB.respect = std::max(kinB.respect, .52f);
            kinA.obligation = std::max(kinA.obligation, .38f);
            kinB.obligation = std::max(kinB.obligation, .38f);
            extendedKinDegree[candidate.firstHousehold] = 1;
            extendedKinDegree[candidate.secondHousehold] = 1;
        }

        const int ageGap = std::abs(static_cast<int>(a.age) - static_cast<int>(b.age));
        const float friendshipChance = .06f + .16f * clamp01(1.f - ageGap / 50.f);
        if (w.randomFor(a.entity.value, b.entity.value, 0x4e45494748465244ULL) < friendshipChance) {
            a.establishRelationship(b.entity, strengthA, trustA, RelationshipFriend);
            b.establishRelationship(a.entity, strengthB, trustB, RelationshipFriend);
        }
    }

    // Give each worker/student a small local social network at their normal
    // destination. A sparse chain keeps relationships personal without
    // creating a complete employee-to-employee clique at large sites.
    std::vector<std::vector<int>> peopleBySite(w.loot.size());
    for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
        const Survivor& s = w.sv[i];
        if (!s.alive || s.inpatient || s.workSite < 0 || s.workSite >= static_cast<int>(w.loot.size())) continue;
        if (s.lifeStatus == LifeStatus::Employed || s.lifeStatus == LifeStatus::Student)
            peopleBySite[s.workSite].push_back(i);
    }
    for (std::vector<int>& group : peopleBySite) {
        if (group.size() < 2) continue;
        std::shuffle(group.begin(), group.end(), w.rng);
        for (size_t i = 1; i < group.size(); ++i) {
            const int first = group[i - 1], second = group[i];
            const RelationshipFlag kind = w.sv[first].lifeStatus == LifeStatus::Student
                ? RelationshipClassmate : RelationshipCoworker;
            const float strength = w.rnd(.18f, .52f);
            const float trust = w.rnd(.32f, .74f);
            w.sv[first].establishRelationship(w.sv[second].entity, strength, trust, kind);
            w.sv[second].establishRelationship(w.sv[first].entity, strength, trust, kind);
            const int ageGap = std::abs(static_cast<int>(w.sv[first].age) -
                                        static_cast<int>(w.sv[second].age));
            const float friendshipChance = .05f + .17f * clamp01(1.f - ageGap / 55.f);
            if (w.randomFor(w.sv[first].entity.value, w.sv[second].entity.value,
                            0x574f524b46524945ULL) < friendshipChance) {
                w.sv[first].establishRelationship(w.sv[second].entity,
                    strength, trust, RelationshipFriend);
                w.sv[second].establishRelationship(w.sv[first].entity,
                    strength, trust, RelationshipFriend);
            }
        }
    }

    // At the six o'clock start, workers whose shifts have begun are already at
    // their workplaces. Everyone else begins at their assigned home or care
    // location, so the map has a realistic spread of occupied destinations.
    for (Survivor& s : w.sv) {
        if (!s.alive || s.inpatient || s.workSite < 0 || s.workSite >= static_cast<int>(w.loot.size())) continue;
        if (w.loot[s.workSite].type == SiteType::Hospital) continue; // hospital staff were placed by shift/floor above
        const bool student = s.lifeStatus == LifeStatus::Student;
        if (s.lifeStatus != LifeStatus::Employed && !student) continue;
        const unsigned hour = static_cast<unsigned>((w.simSeconds / SECONDS_PER_HOUR) % 24);
        const bool onShift = s.nightShift ? (hour >= s.shiftStartHour || hour < s.shiftEndHour)
                                          : (hour >= s.shiftStartHour && hour < s.shiftEndHour);
        if (!onShift) continue;
        s.pos = w.loot[s.workSite].pos;
        if (!student) s.pos.z += static_cast<float>(s.workFloor) * FLOOR_HEIGHT_M;
        s.buildingSite = w.loot[s.workSite].type == SiteType::Park ? -1 : s.workSite;
        s.floor = student ? 0 : s.workFloor;
    }

    // Workers and students away from home start with one packed meal when
    // their household has food. The same transfer happens when they leave
    // home for a later shift, so work schedules do not make home supplies
    // inaccessible during a normal workday.
    for (Survivor& s : w.sv) {
        if (!s.alive || s.inpatient || s.workSite < 0 ||
            s.homeSite < 0 || s.homeSite >= static_cast<int>(w.loot.size())) continue;
        if (dist2(s.pos, w.loot[s.homeSite].pos) <= 3600.f) continue;
        if (w.loot[s.homeSite].stock > 0) {
            --w.loot[s.homeSite].stock;
            ++s.food;
        }
        const int packedWater = std::min({3, w.loot[s.homeSite].waterStock, 3 - s.water});
        if (packedWater > 0) {
            w.loot[s.homeSite].waterStock -= packedWater;
            s.water += packedWater;
            w.waterCollected += static_cast<std::uint64_t>(packedWater);
            w.recordEvent(World::EventKind::WaterCollected, s.entity,
                          w.loot[s.homeSite].entity, s.pos, static_cast<float>(packedWater));
        }
    }

    // Hospital ground zero begins with several infected arrivals so the
    // opening outbreak has a real chance to escape the first room. Seed only
    // actual inpatients, each in a distinct assigned bed; all then follow the
    // same bite-incubation and reanimation rules as later infections.
    int seededIndexCases = w.initialInfectionCount;
    if (origin == GroundZeroOrigin::Hospital) {
        std::vector<std::pair<float, int>> inpatientCandidates;
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
            const Survivor& s = w.sv[i];
            if (!s.alive || !s.inpatient || s.indexCase) continue;
            inpatientCandidates.emplace_back(
                w.randomFor(s.entity.value, 0, 0x494e444558434153ULL), i);
        }
        std::sort(inpatientCandidates.begin(), inpatientCandidates.end(),
            [](const auto& a, const auto& b) {
                return a.first == b.first ? a.second < b.second : a.first < b.first;
            });
        for (const auto& rankedCase : inpatientCandidates) {
            if (seededIndexCases >= targetIndexCases) break;
            Survivor& s = w.sv[rankedCase.second];
            s.indexCase = true;
            s.infection = Survivor::InfectionState::Incubating;
            s.biteSeverity = w.rnd(.55f, .95f);
            s.outbreakAwareness = .30f;
            recordOutbreakEvidence(w, s, crisisEvidenceBit(CrisisEvidence::Bitten), s.entity);
            s.crisisState = crisisStateFor(s.outbreakAwareness);
            s.infectionOriginPos = s.pos;
            s.infectionSecondsRemaining = static_cast<std::uint64_t>(
                incubationHoursFromRoll(w.rnd01()) * SECONDS_PER_HOUR);
            s.infectionLastUpdateSeconds = w.simSeconds;
            s.infectionSymptomThresholdSeconds = s.infectionSecondsRemaining * 3 / 10;
            s.lastBiteSeconds = w.simSeconds;
            s.hidingWound = w.rnd01() < .7f;
            ++seededIndexCases;
            ++w.infections;
            w.recordEvent(World::EventKind::IndexCaseSeeded, {}, s.entity, s.pos, s.biteSeverity);
            ++w.crisisStateTransitions;
            w.recordEvent(World::EventKind::CrisisStateChanged, s.entity, {}, s.pos,
                          static_cast<float>(static_cast<std::uint8_t>(s.crisisState)));
        }
    }
    w.initialInfectionCount = seededIndexCases;

    // A small amount of occupation- and household-specific equipment exists
    // before the outbreak. These are personal carried items, separate from
    // the finite stocks that can later be scavenged at local sites. Inpatients
    // do not receive ordinary household or work equipment while hospitalized.
    for (Survivor& s : w.sv) {
        if (s.inpatient) continue;
        if (s.workSite >= 0 && s.workSite < static_cast<int>(w.loot.size())) {
            const SiteType workType = w.loot[s.workSite].type;
            if (workType == SiteType::Police && w.rnd01() < .72f) {
                s.weapon = WeaponKind::Handgun;
                s.ammunition = 18 + static_cast<int>(w.rnd(0.f, 13.f));
            }
            if ((s.occupation == Occupation::Healthcare || s.occupation == Occupation::AnimalCare) &&
                (workType == SiteType::Hospital || workType == SiteType::Clinic ||
                 workType == SiteType::Pharmacy || workType == SiteType::VeterinaryClinic) &&
                w.rnd01() < .55f)
                s.medicalItems = 1;
            if ((s.occupation == Occupation::Repair || s.occupation == Occupation::Construction ||
                 s.occupation == Occupation::Agriculture || s.occupation == Occupation::AnimalCare) &&
                w.rnd01() < .55f)
                s.toolItems = 1;
        }
        if (s.age >= 16 && s.weapon == WeaponKind::None) {
            // Ordinary household and work gear: kitchen knives, a bat in the
            // closet, axes for people who work with their hands.
            const bool handsOn = s.occupation == Occupation::Agriculture ||
                s.occupation == Occupation::Construction || s.occupation == Occupation::Repair;
            if (w.rnd01() < (handsOn ? .45f : .30f)) {
                const float k = w.rnd01();
                s.weapon = (handsOn && k < .5f) ? WeaponKind::Axe :
                           (k < .45f ? WeaponKind::Knife : (k < .85f ? WeaponKind::Bat : WeaponKind::Axe));
                s.weaponDurability = meleeDurabilityFor(s.weapon);
            }
        }
        if (s.householdId < 0 || s.householdId >= static_cast<int>(w.households.size())) continue;
        const Household& household = w.households[s.householdId];
        if (!household.prepper || s.age < 18) continue;
        const bool head = household.headMember == static_cast<int>(s.id);
        if (head) {
            s.weapon = w.rnd01() < .68f ? WeaponKind::Shotgun : WeaponKind::Handgun;
            s.ammunition = s.weapon == WeaponKind::Shotgun ? 8 + static_cast<int>(w.rnd(0.f, 9.f))
                                                            : 12 + static_cast<int>(w.rnd(0.f, 19.f));
            s.medicalItems = std::max(s.medicalItems, 1);
            s.toolItems = std::max(s.toolItems, 1);
        } else if (w.rnd01() < .22f && s.weapon == WeaponKind::None) {
            s.weapon = WeaponKind::Handgun;
            s.ammunition = 6 + static_cast<int>(w.rnd(0.f, 13.f));
        }
    }

    for (Survivor& s : w.sv) s.initializeKnownLoot(w.loot.size());
    w.survivorGrid.build(w.sv);
    w.scentGrid.build(w.sv, 500.f, 16.f);
    w.siteGrid.build(w.loot, 500.f);
    w.roadGrid.build(w.roads);
    attachSitesToRoads(w);
    for (Survivor& person : w.sv)
        if (person.buildingSite >= 0 && person.buildingSite < static_cast<int>(w.loot.size()))
            person.roadSegmentHint = w.loot[person.buildingSite].roadAccessSegmentId;
    buildRoadRoutes(w);
    if (delayOutbreak) {
        w.outbreakPending = true;
        w.outbreakStartSeconds = w.simSeconds + outbreakDelaySeconds;
        w.pendingOrigin = origin;
        w.pendingIndexCases = origin == GroundZeroOrigin::Hospital
            ? (indexCases > 0 ? std::clamp(indexCases, 1, 8) : 1 + static_cast<int>(seed % 8))
            : 1;
    }
    if (supplyEnabled) initSupplyChain(w);
    return w;
}

void seedDelayedOutbreak(World& w) {
    if (!w.outbreakPending) return;
    w.outbreakPending = false;
    const bool hospitalOrigin = w.pendingOrigin == GroundZeroOrigin::Hospital;
    std::vector<std::pair<float, int>> candidates;
    auto collect = [&](auto&& eligible) {
        candidates.clear();
        for (int i = 0; i < static_cast<int>(w.sv.size()); ++i) {
            const Survivor& s = w.sv[i];
            if (!s.alive || s.infection != Survivor::InfectionState::None || !eligible(s)) continue;
            candidates.emplace_back(w.randomFor(s.entity.value, 0, 0x44454c4159454442ULL), i);
        }
    };
    if (hospitalOrigin) {
        // Inpatients first, then hospital staff if there are fewer inpatients than
        // index cases, so ground zero always stays inside the hospital.
        collect([](const Survivor& s) { return s.inpatient; });
        const std::size_t inpatients = candidates.size();
        int hospitalSite = -1;
        for (int i = 0; i < static_cast<int>(w.loot.size()); ++i)
            if (w.loot[i].type == SiteType::Hospital) { hospitalSite = i; break; }
        if (static_cast<int>(inpatients) < w.pendingIndexCases && hospitalSite >= 0) {
            std::vector<std::pair<float, int>> inpatientList = candidates;
            collect([&](const Survivor& s) { return !s.inpatient && s.workSite == hospitalSite; });
            std::sort(candidates.begin(), candidates.end());
            candidates.insert(candidates.begin(), inpatientList.begin(), inpatientList.end());
        }
    }
    if (candidates.empty())
        collect([&](const Survivor& s) {
            return !s.inpatient && s.age >= 18 &&
                   (w.pendingOrigin != GroundZeroOrigin::Workplace || s.workSite >= 0);
        });
    if (!hospitalOrigin)
        std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
            return a.first == b.first ? a.second < b.second : a.first < b.first;
        });
    else {
        // Sort inpatients among themselves, then staff among themselves (already in that order).
        std::stable_sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) {
            const bool ai = w.sv[a.second].inpatient, bi = w.sv[b.second].inpatient;
            if (ai != bi) return ai;
            return a.first == b.first ? a.second < b.second : a.first < b.first;
        });
    }
    int seeded = 0;
    for (const auto& c : candidates) {
        if (seeded >= w.pendingIndexCases) break;
        Survivor& s = w.sv[c.second];
        s.indexCase = true;
        s.infection = Survivor::InfectionState::Incubating;
        s.biteSeverity = w.rnd(.55f, .95f);
        s.outbreakAwareness = .30f;
        recordOutbreakEvidence(w, s, crisisEvidenceBit(CrisisEvidence::Bitten), s.entity);
        s.crisisState = crisisStateFor(s.outbreakAwareness);
        s.infectionOriginPos = s.pos;
        s.infectionSecondsRemaining = static_cast<std::uint64_t>(
            incubationHoursFromRoll(w.rnd01()) * SECONDS_PER_HOUR);
        s.infectionLastUpdateSeconds = w.simSeconds;
        s.infectionSymptomThresholdSeconds = s.infectionSecondsRemaining * 3 / 10;
        s.lastBiteSeconds = w.simSeconds;
        s.hidingWound = w.rnd01() < .7f;
        if (seeded == 0) w.patientZero = c.second;
        ++seeded;
        ++w.infections;
        w.recordEvent(World::EventKind::IndexCaseSeeded, {}, s.entity, s.pos, s.biteSeverity);
        ++w.crisisStateTransitions;
        w.recordEvent(World::EventKind::CrisisStateChanged, s.entity, {}, s.pos,
                      static_cast<float>(static_cast<std::uint8_t>(s.crisisState)));
        w.scheduleSurvivor(static_cast<std::uint32_t>(c.second), w.simSeconds, WakeReason::Threat);
    }
    w.initialInfectionCount = seeded;
}

void writeMapSvg(const World& w, const char* path, bool showPopulation) {
    std::ofstream out(path);
    if (!out) return;
    constexpr float pad = 34.f, size = 940.f;
    const auto x = [&](float v) { return pad + size * v / WORLD_WIDTH_M; };
    const auto y = [&](float v) { return pad + size * v / WORLD_HEIGHT_M; };
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1008 1008\">\n"
        << "<rect width=\"1008\" height=\"1008\" fill=\"#e9e5d7\"/>\n"
        << "<text x=\"34\" y=\"25\" font-family=\"sans-serif\" font-size=\"18\" font-weight=\"bold\">Newton County simulation - day "
        << (w.dayNumber() + 1) << "</text>\n"
        << "<rect x=\"34\" y=\"34\" width=\"940\" height=\"940\" fill=\"#dce7cf\" stroke=\"#465342\" stroke-width=\"2\"/>\n";
    for (const Road& road : w.roads) {
        const char* color = road.classId == 0 ? "#f4efdc" : (road.classId == 1 ? "#c6bba2" : "#aaa28f");
        const float width = road.classId == 0 ? 6.f : (road.classId == 1 ? 3.5f : 1.4f);
        out << "<line x1=\"" << x(road.a.x) << "\" y1=\"" << y(road.a.y)
            << "\" x2=\"" << x(road.b.x) << "\" y2=\"" << y(road.b.y)
            << "\" stroke=\"" << color << "\" stroke-width=\"" << width << "\" stroke-linecap=\"round\"/>\n";
    }
    for (const Loot& site : w.loot) {
        const char* color = "#96734c"; float radius = 2.1f;
        if (site.type == SiteType::Home) { color = "#6c7d8e"; radius = 1.15f; }
        else if (site.type == SiteType::Farm || site.type == SiteType::PoultryFarm) { color = "#758c46"; radius = 2.f; }
        else if (site.type == SiteType::Hospital || site.type == SiteType::Clinic ||
                 site.type == SiteType::Pharmacy) { color = "#b64040"; radius = 3.6f; }
        else if (site.type == SiteType::School || site.type == SiteType::Government || site.type == SiteType::Police || site.type == SiteType::Fire) { color = "#664a8a"; radius = 3.4f; }
        else if (site.type == SiteType::Grocery || site.type == SiteType::Convenience ||
                 site.type == SiteType::GasStation || site.type == SiteType::GunStore ||
                 site.type == SiteType::Motel || site.type == SiteType::FoodProcessor ||
                 site.type == SiteType::FoodWarehouse) { color = "#d18a37"; radius = 2.7f; }
        else if (site.type == SiteType::AutoRepair || site.type == SiteType::Lumberyard ||
                 site.type == SiteType::FarmSupply || site.type == SiteType::VeterinaryClinic) {
            color = "#5e8b7e"; radius = 2.5f;
        }
        else if (site.type == SiteType::WaterSource) { color = "#3d9aa8"; radius = 2.8f; }
        out << "<circle cx=\"" << x(site.pos.x) << "\" cy=\"" << y(site.pos.y) << "\" r=\"" << radius
            << "\" fill=\"" << color << "\" opacity=\".82\"/>\n";
    }
    if (showPopulation) {
        for (const Survivor& s : w.sv) if (s.alive) {
            const char* color = "#365a72";
            if (s.infection != Survivor::InfectionState::None) color = "#c62b34";
            else if (s.crisisState == CrisisState::Concerned) color = "#76a9c2";
            else if (s.crisisState == CrisisState::Alerted) color = "#e2a93b";
            else if (s.crisisState == CrisisState::Survival) color = "#cf7040";
            out << "<circle cx=\"" << x(s.pos.x) << "\" cy=\"" << y(s.pos.y)
                << "\" r=\"1.15\" fill=\"" << color << "\" opacity=\".7\"/>\n";
        }
        for (const Zombie& z : w.zb) if (z.alive)
            out << "<circle cx=\"" << x(z.pos.x) << "\" cy=\"" << y(z.pos.y) << "\" r=\"2.4\" fill=\"#1c1b20\"/>\n";
    }
    for (const Community& c : w.communities) {
        out << "<text x=\"" << x(c.center.x) + 5.f << "\" y=\"" << y(c.center.y) - 5.f
            << "\" font-family=\"sans-serif\" font-size=\"11\" fill=\"#283329\">" << c.name << "</text>\n";
    }
    if (w.patientZero >= 0 && w.patientZero < static_cast<int>(w.sv.size())) {
        const Vec p = w.sv[w.patientZero].pos;
        out << "<circle cx=\"" << x(p.x) << "\" cy=\"" << y(p.y) << "\" r=\"7\" fill=\"none\" stroke=\"#d51e32\" stroke-width=\"2.5\"/>\n";
    }
    out << "<rect x=\"36\" y=\"890\" width=\"525\" height=\"75\" rx=\"5\" fill=\"#fff\" opacity=\".88\"/>\n"
        << "<text x=\"48\" y=\"918\" font-family=\"sans-serif\" font-size=\"11\">Roads | homes | farms | businesses | health and public services</text>\n"
        << "<circle cx=\"54\" cy=\"940\" r=\"4\" fill=\"#365a72\"/><text x=\"63\" y=\"944\" font-family=\"sans-serif\" font-size=\"11\">routine</text>\n"
        << "<circle cx=\"124\" cy=\"940\" r=\"4\" fill=\"#76a9c2\"/><text x=\"133\" y=\"944\" font-family=\"sans-serif\" font-size=\"11\">concerned</text>\n"
        << "<circle cx=\"216\" cy=\"940\" r=\"4\" fill=\"#e2a93b\"/><text x=\"225\" y=\"944\" font-family=\"sans-serif\" font-size=\"11\">alerted</text>\n"
        << "<circle cx=\"294\" cy=\"940\" r=\"4\" fill=\"#cf7040\"/><text x=\"303\" y=\"944\" font-family=\"sans-serif\" font-size=\"11\">survival mode</text>\n"
        << "<circle cx=\"411\" cy=\"940\" r=\"4\" fill=\"#c62b34\"/><text x=\"420\" y=\"944\" font-family=\"sans-serif\" font-size=\"11\">infected</text>\n"
        << "<circle cx=\"488\" cy=\"940\" r=\"4\" fill=\"#1c1b20\"/><text x=\"497\" y=\"944\" font-family=\"sans-serif\" font-size=\"11\">zombies</text>\n"
        << "<text x=\"924\" y=\"65\" font-family=\"sans-serif\" font-size=\"17\" font-weight=\"bold\">N</text>"
        << "<path d=\"M932 73 L927 87 L932 83 L937 87 Z\" fill=\"#283329\"/>\n</svg>\n";
}
