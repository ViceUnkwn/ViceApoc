#include "sim/shelter.h"

float shelterSturdiness(SiteType t) {
    switch (t) {
    case SiteType::Police: return .90f;
    case SiteType::Bank: return .85f;
    case SiteType::Fire: return .75f;
    case SiteType::GunStore: return .75f;
    case SiteType::Government: case SiteType::Factory: case SiteType::Utility: return .70f;
    case SiteType::School: case SiteType::Warehouse: case SiteType::FoodWarehouse:
    case SiteType::FoodProcessor: return .65f;
    case SiteType::Hospital: return .60f;
    case SiteType::Church: case SiteType::Hardware: case SiteType::Lumberyard: return .55f;
    case SiteType::Home: case SiteType::Motel: return .50f;
    case SiteType::Clinic: case SiteType::AutoRepair: case SiteType::FarmSupply: return .45f;
    case SiteType::Grocery: case SiteType::Convenience: case SiteType::Pharmacy:
    case SiteType::Restaurant: return .38f;
    case SiteType::Park: case SiteType::WaterSource: return 0.f;
    default: return .35f;
    }
}

float shelterTrust(SiteType t) {
    switch (t) {
    case SiteType::Home: return 1.f;
    case SiteType::Police: return .95f;
    case SiteType::Hospital: return .90f;
    case SiteType::Church: case SiteType::Fire: return .80f;
    case SiteType::Government: return .60f;
    case SiteType::School: case SiteType::Grocery: case SiteType::Hardware: return .50f;
    case SiteType::Park: case SiteType::WaterSource: return 0.f;
    default: return .30f;
    }
}

bool isShelterSite(SiteType t) { return t != SiteType::Park && t != SiteType::WaterSource; }
bool canBarricade(SiteType t) { return isShelterSite(t) && t != SiteType::Hospital; }

float barricadeCap(const Loot& site, float skill) {
    return clamp01(std::clamp(shelterSturdiness(site.type) * 1.1f, .30f, 1.f) *
                   (.85f + .30f * clamp01(skill)));
}

bool survivorMayShelterAt(const World& w, const Survivor& s, int site) {
    if (site < 0 || site >= static_cast<int>(w.loot.size())) return false;
    const Loot& b = w.loot[site];
    if (!isShelterSite(b.type)) return false;
    return b.barricade < .30f || site == s.homeSite || site == s.workSite ||
           site == s.buildingSite;
}

int evacuationSiteFor(const World& w, const Survivor& s) {
    if (s.evacuationSite >= 0 && s.evacuationSite < static_cast<int>(w.loot.size()))
        return s.evacuationSite;
    return s.homeSite;
}

int chooseShelterSite(const World& w, const Survivor& s, const Percept& p) {
    const int siteCount = static_cast<int>(w.loot.size());
    // How far a frightened person is willing to run for cover.
    const float reach = 300.f + 300.f * s.t.fitness;
    const Vec me = s.pos;
    const bool zombieKnown = p.hasThreatPos;
    const Vec threat = p.threatPos;

    auto scoreSite = [&](int site) -> float {
        if (site < 0 || site >= siteCount || !survivorMayShelterAt(w, s, site)) return -1.f;
        const Loot& b = w.loot[site];
        const bool here = s.buildingSite == site;
        // A zombie already inside rules the current building out.
        if (here && p.zIdx >= 0 && p.zIdx < static_cast<int>(w.zb.size()) &&
            w.zb[p.zIdx].buildingSite == site) return -1.f;
        Vec door = b.entrancePos;
        door.z = b.pos.z;
        const float d = here ? 0.f : std::sqrt(dist2XY(me, door));
        if (d > reach) return -1.f;
        float value = .5f * shelterSturdiness(b.type) + .5f * shelterTrust(b.type);
        if (site == s.homeSite) value = std::min(1.f, value + .20f); // the default is to go home
        value += .15f * b.barricade;
        float directionPenalty = 1.f;
        if (zombieKnown && !here) {
            const float toDoorX = door.x - me.x, toDoorY = door.y - me.y;
            const float toThreatX = threat.x - me.x, toThreatY = threat.y - me.y;
            const float doorLen = std::sqrt(toDoorX * toDoorX + toDoorY * toDoorY);
            const float threatLen = std::sqrt(toThreatX * toThreatX + toThreatY * toThreatY);
            const float threatToDoor = std::sqrt(dist2XY(threat, door));
            if (threatToDoor < 25.f) return -1.f; // the zombie is already at that door
            if (doorLen > 1.f && threatLen > 1.f) {
                const float cosine = (toDoorX * toThreatX + toDoorY * toThreatY) / (doorLen * threatLen);
                if (cosine > 0.f) directionPenalty -= .85f * cosine; // do not run toward it
            }
            if (threatToDoor < d) directionPenalty *= .5f;
        }
        return value * directionPenalty / (1.f + d / 200.f);
    };

    int best = -1;
    float bestScore = .10f; // below this nothing is worth the trip
    auto consider = [&](int site) {
        const float score = scoreSite(site);
        if (score > bestScore) { bestScore = score; best = site; }
    };
    consider(s.homeSite);
    consider(s.workSite);
    if (s.buildingSite >= 0) consider(s.buildingSite);
    w.siteGrid.forEach(me, reach, 24.f, [&](int site) { consider(site); });
    return best;
}

void beginSheltering(World& w, Survivor& s, int site) {
    if (site < 0 || site >= static_cast<int>(w.loot.size())) return;
    const float knowledge = clamp01((s.outbreakAwareness - .12f) / .55f);
    const std::uint64_t stay = static_cast<std::uint64_t>(
        (2.f + 6.f * knowledge) * static_cast<float>(SECONDS_PER_HOUR));
    const std::uint64_t until = w.simSeconds + stay;
    if (s.shelterSite != site || w.simSeconds >= s.shelterStayUntilSeconds)
        ++w.shelter.shelterInPlaceStarts;
    s.shelterSite = site;
    s.shelterSeekUntilSeconds = 0;
    s.shelterStayUntilSeconds = std::max(s.shelterStayUntilSeconds, until);
    // Someone holed up in a refuge is not on the job.
    s.crisisShelterUntilSeconds = std::max(s.crisisShelterUntilSeconds, s.shelterStayUntilSeconds);
}
