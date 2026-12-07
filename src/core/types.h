#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <ostream>
#include <random>
#include <queue>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include "core/math.h"
#include "core/ecs.h"

// Simulation time advances independently of wall-clock time. One second is
// the smallest modeled time unit; the event clock can jump over idle seconds.
inline constexpr std::uint64_t SIM_SECONDS_PER_TICK = 1;
inline constexpr std::uint64_t SECONDS_PER_MINUTE = 60;
inline constexpr std::uint64_t SECONDS_PER_HOUR = 60 * SECONDS_PER_MINUTE;
inline constexpr std::uint64_t SECONDS_PER_DAY = 24 * SECONDS_PER_HOUR;

// Food model tuning units. A food item is one meal, with three meals covering
// one baseline ration-day. Hunger is an appetite signal; body reserves govern
// long-term health decline and are intentionally a separate state.
inline constexpr std::uint64_t HUNGER_FULL_SECONDS = 12 * SECONDS_PER_HOUR;
inline constexpr std::uint64_t MIN_MEAL_INTERVAL_SECONDS = 4 * SECONDS_PER_HOUR;
inline constexpr float HUNGER_RELIEF_PER_MEAL = 0.75f;
inline constexpr float MEALS_PER_RATION_DAY = 3.f;
// Water is measured in one-liter units. Three units per day is the baseline
// civilian requirement; thirst is a short-term signal while reserve days model
// the slower health impact of dehydration.
inline constexpr std::uint64_t THIRST_FULL_SECONDS = 8 * SECONDS_PER_HOUR;
inline constexpr std::uint64_t MIN_DRINK_INTERVAL_SECONDS = 2 * SECONDS_PER_HOUR;
// A liter clears the short-term thirst signal; three liters restore one full
// hydration-reserve day. Keeping these separate makes the long-term water
// budget match the stated baseline requirement of three liters per day.
inline constexpr float THIRST_RELIEF_PER_LITER = 1.f;
inline constexpr float WATER_UNITS_PER_DAY = 3.f;
inline constexpr float WATER_RESERVE_MIN_DAYS = 3.f;
inline constexpr float WATER_RESERVE_MAX_DAYS = 5.f;
inline constexpr float DEHYDRATION_FATAL_DAYS = 5.f;
// Agriculture uses abstract but auditable input units: one seed unit supports
// 100 meal portions, and poultry production consumes half a feed unit per
// meal. Farms start with enough inputs for about 120 full worker shifts.
inline constexpr float FARM_SEED_MEALS_PER_UNIT = 100.f;
inline constexpr float POULTRY_FEED_UNITS_PER_MEAL = 0.5f;
inline constexpr float FARM_STARTING_INPUT_SHIFTS = 120.f;
inline constexpr float FARM_RESTOCK_RESERVE_SHIFTS = 10.f;
inline constexpr int FARM_SEED_CARRY_CAP = 20;
inline constexpr int FARM_FEED_CARRY_CAP = 600;
inline constexpr std::uint64_t FATIGUE_AWAKE_SECONDS_TO_FULL = 16 * SECONDS_PER_HOUR;
inline constexpr std::uint64_t FATIGUE_REST_SECONDS_TO_EMPTY = 8 * SECONDS_PER_HOUR;
inline constexpr float BODY_RESERVE_MIN_DAYS = 14.f;
inline constexpr float BODY_RESERVE_MAX_DAYS = 21.f;
inline constexpr float STARVATION_FATAL_DAYS = 30.f;

// Newton County is about 625 square miles. A square equal-area working extent
// gives the prototype a stable metric coordinate system while town geometry is
// refined. This is a simulation canvas, not the county's surveyed boundary.
inline constexpr float WORLD_WIDTH_M = 40234.f;
inline constexpr float WORLD_HEIGHT_M = 40234.f;
inline constexpr int DEFAULT_COUNTY_POPULATION = 20000;
inline constexpr int COUNTY_SCALE_TARGET_POPULATION = 50000;
inline constexpr float FLOOR_HEIGHT_M = 3.4f;
inline constexpr float WORLD_MAX_ELEVATION_M = 512.f;
// At the 50k scenario scale these approximate the county's 1,251 employer
// establishments (2023) and 1,414 farms (2022), scaled from the 62,263 July
// 2025 county estimate. The scenario deliberately remains smaller than the
// real county and is not a block-level replica.
inline constexpr int DEFAULT_BUSINESS_SITES = 1004;
inline constexpr int DEFAULT_FARMS = 1136;

enum class LifeStatus { Employed, Student, Retired, Caregiver, Unemployed, UnableToWork, COUNT };
enum class Occupation {
    None, Healthcare, Education, Retail, FoodService, FoodProcessing, Manufacturing,
    Transportation, Construction, Agriculture, AnimalCare, PublicSafety, Utilities,
    Office, HomeCare, Repair, Hospitality, Government, COUNT
};
inline constexpr int N_OCCUPATIONS = static_cast<int>(Occupation::COUNT);
inline constexpr const char* OCCUPATION_NAME[N_OCCUPATIONS] = {
    "None", "Healthcare", "Education", "Retail", "Food service", "Food processing",
    "Manufacturing", "Transportation", "Construction", "Agriculture", "Animal care",
    "Public safety", "Utilities", "Office", "Home care", "Repair", "Hospitality", "Government"};

enum class Skill { Medical, Farming, AnimalCare, Mechanical, Construction, Cooking, Leadership,
                   Security, Negotiation, Driving, Awareness, COUNT };
inline constexpr int N_SKILLS = static_cast<int>(Skill::COUNT);
inline constexpr const char* SKILL_NAME[N_SKILLS] = {
    "medical", "farming", "animal-care", "mechanical", "construction", "cooking",
    "leadership", "security", "negotiation", "driving", "awareness"};

enum class SiteType { Home, Grocery, Convenience, Restaurant, Hospital, Clinic, School,
                      Police, Fire, Farm, PoultryFarm, FeedStore, Warehouse, Factory,
                      Hardware, GasStation, Utility, Government, Church, Park,
                      Pharmacy, Motel, AutoRepair, GunStore, Lumberyard, FarmSupply,
                      VeterinaryClinic, Bank, FoodProcessor, FoodWarehouse, WaterSource, COUNT };
inline constexpr int N_SITE_TYPES = static_cast<int>(SiteType::COUNT);
inline constexpr const char* SITE_TYPE_NAME[N_SITE_TYPES] = {
    "home", "grocery", "convenience", "restaurant", "hospital", "clinic", "school",
    "police", "fire", "farm", "poultry-farm", "feed-store", "warehouse", "factory",
    "hardware", "gas-station", "utility", "government", "church", "park", "pharmacy",
    "motel", "auto-repair", "gun-store", "lumberyard", "farm-supply", "veterinary-clinic", "bank",
    "food-processor", "food-warehouse", "spring-well"};
enum class GroundZeroOrigin { Hospital, Home, Workplace, Street };

enum class DayPhase { Night, Dawn, Day, Dusk };
enum class CrisisState : std::uint8_t { Routine, Concerned, Alerted, Survival };
inline constexpr const char* CRISIS_STATE_NAME[] = {"routine", "concerned", "alerted", "survival"};

enum class CrisisEvidence : std::uint16_t {
    ZombieSeen = 1u << 0,
    ZombieHeard = 1u << 1,
    SymptomSeen = 1u << 2,
    BiteSeen = 1u << 3,
    Bitten = 1u << 4,
    DeathWitnessed = 1u << 5,
    RumorHeard = 1u << 6,
    SymptomsExperienced = 1u << 7,
    ReanimationSeen = 1u << 8
};
inline constexpr std::uint16_t crisisEvidenceBit(CrisisEvidence evidence) {
    return static_cast<std::uint16_t>(evidence);
}
inline constexpr std::uint16_t CRISIS_EVIDENCE_BITS[] = {
    crisisEvidenceBit(CrisisEvidence::ZombieSeen),
    crisisEvidenceBit(CrisisEvidence::ZombieHeard),
    crisisEvidenceBit(CrisisEvidence::SymptomSeen),
    crisisEvidenceBit(CrisisEvidence::BiteSeen),
    crisisEvidenceBit(CrisisEvidence::Bitten),
    crisisEvidenceBit(CrisisEvidence::DeathWitnessed),
    crisisEvidenceBit(CrisisEvidence::RumorHeard),
    crisisEvidenceBit(CrisisEvidence::SymptomsExperienced),
    crisisEvidenceBit(CrisisEvidence::ReanimationSeen)
};
inline constexpr const char* CRISIS_EVIDENCE_NAME[] = {
    "zombie_seen", "zombie_heard", "symptom_seen", "bite_seen",
    "bitten", "death_witnessed", "rumor_heard", "symptoms_experienced",
    "reanimation_seen"
};
inline constexpr std::size_t N_CRISIS_EVIDENCE =
    sizeof(CRISIS_EVIDENCE_BITS) / sizeof(CRISIS_EVIDENCE_BITS[0]);

// Facts an individual can learn from direct observation. Rumors stay in a
// separate mask so heard information never masquerades as firsthand knowledge.
enum class OutbreakFact : std::uint8_t { ZombieThreat, BiteTransmission, Reanimation, COUNT };
inline constexpr std::size_t N_OUTBREAK_FACTS = static_cast<std::size_t>(OutbreakFact::COUNT);
inline constexpr std::uint8_t outbreakFactBit(OutbreakFact fact) {
    return static_cast<std::uint8_t>(1u << static_cast<std::uint8_t>(fact));
}
inline constexpr std::uint8_t OUTBREAK_FACT_BITS[N_OUTBREAK_FACTS] = {
    outbreakFactBit(OutbreakFact::ZombieThreat),
    outbreakFactBit(OutbreakFact::BiteTransmission),
    outbreakFactBit(OutbreakFact::Reanimation)
};
inline constexpr const char* OUTBREAK_FACT_NAME[N_OUTBREAK_FACTS] = {
    "zombie-threat", "bite-transmission", "reanimation"
};

inline CrisisState crisisStateFor(float awareness) {
    if (awareness >= 0.70f) return CrisisState::Survival;
    if (awareness >= 0.38f) return CrisisState::Alerted;
    if (awareness >= 0.12f) return CrisisState::Concerned;
    return CrisisState::Routine;
}

inline constexpr std::uint64_t SUNRISE_START = 5 * SECONDS_PER_HOUR;
inline constexpr std::uint64_t DAYLIGHT_START = 7 * SECONDS_PER_HOUR;
inline constexpr std::uint64_t DUSK_START = 17 * SECONDS_PER_HOUR;
inline constexpr std::uint64_t NIGHT_START = 19 * SECONDS_PER_HOUR;

inline float smoothstep01(float x) {
    x = clamp01(x);
    return x * x * (3.f - 2.f * x);
}

inline float daylightAt(std::uint64_t secondsIntoDay) {
    const std::uint64_t time = secondsIntoDay % SECONDS_PER_DAY;
    if (time < SUNRISE_START || time >= NIGHT_START) return 0.f;
    if (time < DAYLIGHT_START) {
        return smoothstep01(static_cast<float>(time - SUNRISE_START) /
                            static_cast<float>(DAYLIGHT_START - SUNRISE_START));
    }
    if (time < DUSK_START) return 1.f;
    return 1.f - smoothstep01(static_cast<float>(time - DUSK_START) /
                              static_cast<float>(NIGHT_START - DUSK_START));
}

// Skew incubation toward the user's desired 1–5 hour common range while
// retaining a hard 12-hour upper bound for rare long cases.
inline float incubationHoursFromRoll(float unitRoll) {
    return 1.f + 11.f * std::pow(clamp01(unitRoll), 2.2f);
}

inline DayPhase dayPhaseAt(std::uint64_t secondsIntoDay) {
    const std::uint64_t time = secondsIntoDay % SECONDS_PER_DAY;
    if (time < SUNRISE_START || time >= NIGHT_START) return DayPhase::Night;
    if (time < DAYLIGHT_START) return DayPhase::Dawn;
    if (time < DUSK_START) return DayPhase::Day;
    return DayPhase::Dusk;
}

inline constexpr const char* DAY_PHASE_NAME[] = {"Night", "Dawn", "Day", "Dusk"};

// ======================= SURVIVORS =======================
enum class Action { Flee, Fight, Hide, Eat, Rest, Scavenge, HelpAlly, JoinGroup, Explore, Commute, Work, ShareFood, Drink, Barricade, COUNT };
constexpr int N_ACTIONS = (int)Action::COUNT;
inline constexpr const char* ACTION_NAME[N_ACTIONS] = {
    "Flee", "Fight", "Hide", "Eat", "Rest", "Scavenge", "HelpAlly", "JoinGroup", "Explore", "Commute", "Work", "ShareFood", "Drink", "Barricade"};

enum class WeaponKind : std::uint8_t { None, Handgun, Shotgun, Rifle, Knife, Bat, Axe, COUNT };
inline constexpr const char* WEAPON_KIND_NAME[static_cast<int>(WeaponKind::COUNT)] = {
    "none", "handgun", "shotgun", "rifle", "knife", "bat", "axe"};
inline constexpr bool isFirearm(WeaponKind k) {
    return k == WeaponKind::Handgun || k == WeaponKind::Shotgun || k == WeaponKind::Rifle;
}
inline constexpr bool isMelee(WeaponKind k) {
    return k == WeaponKind::Knife || k == WeaponKind::Bat || k == WeaponKind::Axe;
}
// Melee hits a fresh weapon survives: roughly 8 kills for a knife, 20 for a
// bat and 45 for an axe against a 1.0 HP zombie.
inline constexpr float meleeDurabilityFor(WeaponKind k) {
    return k == WeaponKind::Knife ? 40.f : (k == WeaponKind::Bat ? 60.f : (k == WeaponKind::Axe ? 90.f : 0.f));
}

// Result of executing the previous action interval. Keeping this separate
// from action time lets reports distinguish useful work from empty decisions.
enum class ActionOutcome : std::uint8_t { Progress, NoTarget, NoResource, NoEffect, COUNT };
inline constexpr const char* ACTION_OUTCOME_NAME[static_cast<int>(ActionOutcome::COUNT)] = {
    "progress", "no-target", "no-resource", "no-effect"};
struct ActionCounters {
    std::uint64_t invocations = 0;
    std::array<std::uint64_t, static_cast<int>(ActionOutcome::COUNT)> outcomes{};
};

// Combat counters explain what the high-level action outcome cannot: for
// example, whether an attack made contact, missed because the target moved,
// or was still recovering. These are cumulative, low-cost counters suitable
// for periodic headless-run summaries.
struct CombatMetrics {
    // Decisions made with a zombie in view, by [armed?][fight, flee, hide, other].
    std::array<std::array<std::uint64_t, 4>, 2> viewDecisions{};
    std::uint64_t survivorFightNoTarget = 0;
    std::uint64_t survivorFightDeadTarget = 0;
    std::uint64_t survivorFightMoveSteps = 0;
    std::uint64_t survivorFightStairSteps = 0;
    std::uint64_t survivorMeleeAttempts = 0;
    std::uint64_t survivorMeleeHits = 0;
    std::uint64_t survivorMeleeMisses = 0;
    std::uint64_t survivorMeleeKills = 0;
    double survivorMeleeDamage = 0.0;
    std::uint64_t survivorShotsFired = 0;
    std::uint64_t survivorShotsHit = 0;
    std::uint64_t survivorShotsMissed = 0;
    std::uint64_t survivorFirearmKills = 0;
    double survivorFirearmDamage = 0.0;

    std::uint64_t zombieAttackNoTarget = 0;
    std::uint64_t zombieAttackDeadTarget = 0;
    std::uint64_t zombieAttackCooldownBlocked = 0;
    std::uint64_t zombieAttackOutOfReach = 0;
    std::uint64_t zombieAttackCrowdBlocked = 0;
    std::uint64_t zombieAttackRetargets = 0;
    std::uint64_t zombieVictimTicksWithMultipleAttackers = 0;
    std::uint64_t zombieBitesBeyondFirstOnVictimTick = 0;
    std::uint64_t zombieMaxAttackersOnVictimTick = 0;
    std::uint64_t duplicateZombieBitesOnVictimTick = 0;
    std::uint64_t duplicateZombieDueEvents = 0;
    std::uint64_t zombieBiteAuditMismatches = 0;
    std::uint64_t zombieBitesOnUninfected = 0;
    std::uint64_t zombieBitesOnInfected = 0;
    std::uint64_t zombieLethalBites = 0;
    double zombieBiteDamage = 0.0;
};

// Shelter-seeking and barricade counters. They explain where fleeing people
// actually went and whether doors held, which the action outcome alone cannot.
struct ShelterMetrics {
    std::uint64_t sought = 0, reached = 0, noDestination = 0, abandoned = 0, compromised = 0;
    std::uint64_t shelterInPlaceStarts = 0;
    std::array<std::uint64_t, N_SITE_TYPES> soughtByType{}, reachedByType{};
    std::uint64_t barricadeActions = 0, barricadesRaised = 0, barricadeBreaches = 0;
    std::uint64_t barricadesOpenedByOccupants = 0;
    double barricadeBuildSeconds = 0.0, zombieBreakSeconds = 0.0;
};

// Snapshot retained for the action carried across the next event interval.
struct Percept {
    float threat = 0, outbreakAwareness = 0, allyNearby = 0, allyHurt = 0, shareNearby = 0, lootNearby = 0;
    float foodNearby = 0, waterNearby = 0, zombieDistance = 1e9f;
    std::uint16_t outbreakEvidence = 0;
    EntityId outbreakEvidenceSource{};
    std::uint8_t outbreakKnowledgeLearned = 0;
    std::array<EntityId, N_OUTBREAK_FACTS> outbreakKnowledgeSources{};
    Vec threatPos; bool hasThreatPos = false; bool zombieClose = false;
    int zIdx = -1, allyIdx = -1, shareIdx = -1, hurtIdx = -1, friendIdx = -1, lootIdx = -1,
        foodIdx = -1, waterIdx = -1, farmWorkIdx = -1, groupSize = 0;
};
struct ZPercept {
    int preyIdx = -1; Vec preyPos; float preyVisible = 0; bool inReach = false;
    int preyBuilding = -1;
    std::uint8_t preyFloor = 0;
    bool preyNeedsStairs = false;
    bool preyNeedsEntrance = false;
    float noise = 0; Vec noisePos;
    int noiseBuilding = -1;
    std::uint8_t noiseFloor = 0;
    bool noiseNeedsDoor = false;
    int scentIdx = -1; Vec scentPos; float scent = 0;
    int scentBuilding = -1;
    std::uint8_t scentFloor = 0;
    bool scentNeedsDoor = false;
    int herdCount = 0; Vec herdPos;
    float memory = 0;
};

// Personality + body. All 0..1.
struct Traits { float courage, empathy, aggression, caution, sociability, greed, fitness, awareness; };
struct Needs  { float hunger = 0.2f, thirst = 0.1f, fatigue = 0.1f, stress = 0.f, morale = 0.7f; };
enum RelationshipFlag : std::uint16_t {
    RelationshipFamily = 1u << 0,
    RelationshipFriend = 1u << 1,
    RelationshipCoworker = 1u << 2,
    RelationshipNeighbor = 1u << 3,
    RelationshipClassmate = 1u << 4,
    RelationshipAcquaintance = 1u << 5,
    RelationshipPartner = 1u << 6,
    RelationshipParent = 1u << 7,
    RelationshipChild = 1u << 8,
    RelationshipSibling = 1u << 9,
    RelationshipRoommate = 1u << 10,
    RelationshipRelative = 1u << 11,
    RelationshipExtendedKin = 1u << 12
};
inline constexpr std::size_t MAX_ACQUAINTANCE_ONLY_BONDS = 64;
enum HouseholdRoleFlag : std::uint16_t {
    HouseholdRoleSingle = 1u << 0,
    HouseholdRoleHead = 1u << 1,
    HouseholdRolePartner = 1u << 2,
    HouseholdRoleParent = 1u << 3,
    HouseholdRoleChild = 1u << 4,
    HouseholdRoleSibling = 1u << 5,
    HouseholdRoleRoommate = 1u << 6,
    HouseholdRoleRelative = 1u << 7
};
struct Bond {
    EntityId other{};
    float familiarity = 0.f;
    float closeness = 0.f;
    float trust = 0.5f;
    float respect = 0.5f;
    float fear = 0.f;
    float resentment = 0.f;
    float obligation = 0.f;
    std::uint16_t flags = 0;
    std::uint64_t formedSeconds = 0;
    std::uint64_t lastInteractionSeconds = 0;
    std::uint64_t lastAidSeconds = 0;
    std::uint32_t interactionCount = 0;
};

struct BiteWitnessMemory {
    EntityId victim{};
    std::uint64_t seenSeconds = 0;
};

struct Survivor {
    Vec pos; Traits t; Needs n;
    std::uint32_t id = 0;
    EntityId entity{};
    int householdId = -1, homeSite = -1, workSite = -1;
    int roadSegmentHint = -1;
    int emergencyWorkSite = -1; // community food work, separate from pre-outbreak occupation
    std::uint16_t householdRoles = 0;
    int hospitalRoom = -1;
    int buildingSite = -1; // interior building occupied right now, if modeled
    std::uint8_t floor = 0;
    LifeStatus lifeStatus = LifeStatus::Employed;
    Occupation occupation = Occupation::None;
    std::array<float, N_SKILLS> skills{};
    std::uint8_t age = 30, shiftStartHour = 8, shiftEndHour = 17;
    std::uint8_t workFloor = 0;
    std::uint64_t lastUpdateSeconds = 0, nextUpdateSeconds = 0;
    std::uint32_t scheduleGeneration = 0;
    bool nightShift = false;
    bool inpatient = false;
    bool crisisEvacuating = false;
    std::uint64_t crisisEvacuationStartSeconds = 0;
    // After an evacuation ends (home reached or abandoned) the person stays off
    // the job until this time, instead of walking out the door and re-evacuating.
    std::uint64_t crisisShelterUntilSeconds = 0;
    bool shelteringFromWork(std::uint64_t now) const { return now < crisisShelterUntilSeconds; }
    // Where an evacuating worker is heading. -1 means home; family
    // reunification (school pickup, relatives) sets this later.
    int evacuationSite = -1;
    // Refuge chosen by shelter-seeking flee. While now < shelterSeekUntil and
    // the person is not inside yet they keep heading there; once inside they
    // hold position until shelterStayUntil unless hunger or thirst forces them out.
    int shelterSite = -1;
    std::uint64_t shelterSeekUntilSeconds = 0, shelterStayUntilSeconds = 0;
    std::uint64_t shelterRetryAfterSeconds = 0;
    float outbreakAwareness = 0.f;
    CrisisState crisisState = CrisisState::Routine;
    std::uint16_t outbreakEvidence = 0;
    std::uint32_t outbreakEvidenceCount = 0;
    std::uint64_t lastOutbreakEvidenceSeconds = 0;
    EntityId lastOutbreakEvidenceSource{};
    std::uint8_t outbreakKnowledge = 0;
    std::uint8_t outbreakRumors = 0;
    std::array<EntityId, N_OUTBREAK_FACTS> outbreakKnowledgeSources{};
    std::array<EntityId, N_OUTBREAK_FACTS> outbreakRumorSources{};
    // Keep both the person who relayed the first rumor and its original
    // witness lineage.  Two independent witness lineages can corroborate a
    // rumor; repeated relays of one story do not count as new evidence.
    std::array<EntityId, N_OUTBREAK_FACTS> outbreakRumorLineageSources{};
    std::array<std::array<EntityId, 2>, N_OUTBREAK_FACTS> outbreakRumorCorroborators{};
    std::array<std::uint8_t, N_OUTBREAK_FACTS> outbreakRumorCorroborationCounts{};
    // Direct observation is certainty 1; accepted hearsay retains a lower
    // confidence that can decay further as it passes between people.
    std::array<float, N_OUTBREAK_FACTS> outbreakFactConfidence{};
    std::array<BiteWitnessMemory, 4> witnessedBites{};
    std::uint8_t nextWitnessedBite = 0;
    std::uint8_t hospitalFloor = 0;
    float hp = 1.f; int food = 1; // food is counted in meal-sized portions
    int water = 0; // carried potable water in one-liter units
    // Sticky scavenging target. It is abandoned when exhausted or when the
    // survivor leaves the scavenging plan, avoiding target switching en route.
    int foodTargetSite = -1;
    std::uint64_t foodPlanStartedSeconds = 0;
    std::uint64_t foodPlanLastProgressSeconds = 0;
    int foodFailedSite = -1;
    std::uint64_t foodRetryAfterSeconds = 0;
    int waterTargetSite = -1;
    int farmInputTargetSite = -1;
    int seedItems = 0, feedItems = 0;
    int medicalItems = 0, toolItems = 0, fuelUnits = 0;
    WeaponKind weapon = WeaponKind::None;
    float weaponDurability = 0.f;   // melee hits left before the weapon breaks
    int ammunition = 0;
    std::uint64_t lastShotSeconds = 0;
    float nutritionReserveDays = 14.f; // remaining energy reserve in baseline ration-days
    float hydrationReserveDays = 4.f; // remaining water reserve in baseline water-days
    std::uint64_t lastMealSeconds = 0;
    std::uint64_t lastDrinkSeconds = 0;
    enum class DeathCause { Starvation, Zombie, Infection, Other, Dehydration, COUNT };
    DeathCause deathCause = DeathCause::Other;
    enum class InfectionState { None, Incubating, Symptomatic };
    InfectionState infection = InfectionState::None;
    float biteSeverity = 0.f;
    Vec infectionOriginPos; // position where this person first became infected
    std::uint64_t infectionSecondsRemaining = 0;
    std::uint64_t infectionLastUpdateSeconds = 0;
    std::uint64_t infectionSymptomThresholdSeconds = 0;
    std::uint64_t lastBiteSeconds = 0;
    EntityId lastBiteSource{};
    std::uint64_t lastThreatWakeSeconds = 0;
    std::uint64_t lastMedicalTreatment = 0;
    bool hidingWound = false;
    bool indexCase = false;
    std::uint64_t lastNoiseSeconds = 0;
    std::uint64_t lastKnowledgeShareSeconds = 0;
    std::uint32_t conflictCount = 0;
    std::uint64_t lastConflictSeconds = 0;
    Action cur = Action::Explore;
    Percept actionPercept{};
    bool hasActionPercept = false;
    bool alive = true;
    float heading = 0.f;
    // --- memory ---
    Vec lastThreatPos; float lastThreatAge = 1e9f;
    std::vector<int> knownLoot;   // sparse site knowledge
    std::vector<std::uint64_t> knownLootBits; // compact membership index for gossip/discovery
    std::size_t lootKnowledgeCursor = 0;
    // Water locations remain a small, resource-specific memory channel so
    // general site gossip cannot crowd out wells and springs at its cap.
    std::vector<int> knownWaterSites;
    std::size_t waterKnowledgeCursor = 0;
    std::vector<int> knownFoodSites;
    std::size_t foodKnowledgeCursor = 0;
    std::vector<Bond> bonds;      // sorted sparse relationship component
    static constexpr std::size_t MAX_KNOWN_LOOT = 96;
    static constexpr std::size_t MAX_KNOWN_WATER_SITES = 64;
    static constexpr std::size_t MAX_KNOWN_FOOD_SITES = 128;
    void initializeKnownLoot(std::size_t siteCount) {
        std::vector<int> initial = std::move(knownLoot);
        knownLoot.clear();
        knownLootBits.assign((siteCount + 63) / 64, 0);
        for (int site : initial) learnLoot(site);
    }
    bool knowsLoot(int site) const {
        if (site < 0) return false;
        const std::size_t word = static_cast<std::size_t>(site) / 64;
        return word < knownLootBits.size() &&
               (knownLootBits[word] & (std::uint64_t{1} << (site % 64))) != 0;
    }
    bool learnLoot(int site) {
        if (site < 0) return false;
        const std::size_t word = static_cast<std::size_t>(site) / 64;
        if (word >= knownLootBits.size()) return false;
        const std::uint64_t mask = std::uint64_t{1} << (site % 64);
        if (knownLootBits[word] & mask) return false;
        if (knownLoot.size() >= MAX_KNOWN_LOOT) return false;
        knownLootBits[word] |= mask;
        knownLoot.push_back(site);
        return true;
    }
    bool knowsWaterSite(int site) const {
        return std::find(knownWaterSites.begin(), knownWaterSites.end(), site) != knownWaterSites.end();
    }
    bool learnWaterSite(int site) {
        if (site < 0 || knowsWaterSite(site) ||
            knownWaterSites.size() >= MAX_KNOWN_WATER_SITES) return false;
        knownWaterSites.push_back(site);
        return true;
    }
    std::size_t absorbLootKnowledge(const Survivor& other, std::size_t maxNewSites) {
        if (knownLoot.size() >= MAX_KNOWN_LOOT || other.knownLoot.empty() || maxNewSites == 0) return 0;
        std::size_t added = 0;
        const std::size_t sourceCount = other.knownLoot.size();
        const std::size_t maxScans = std::min(sourceCount, maxNewSites * 8);
        std::size_t index = lootKnowledgeCursor % sourceCount;
        for (std::size_t scanned = 0; scanned < maxScans && added < maxNewSites; ++scanned) {
            if (learnLoot(other.knownLoot[index])) ++added;
            index = (index + 1) % sourceCount;
        }
        lootKnowledgeCursor = index;
        return added;
    }
    std::size_t absorbWaterKnowledge(const Survivor& other, std::size_t maxNewSites) {
        if (knownWaterSites.size() >= MAX_KNOWN_WATER_SITES ||
            other.knownWaterSites.empty() || maxNewSites == 0) return 0;
        std::size_t added = 0;
        const std::size_t sourceCount = other.knownWaterSites.size();
        const std::size_t maxScans = std::min(sourceCount, maxNewSites * 8);
        std::size_t index = waterKnowledgeCursor % sourceCount;
        for (std::size_t scanned = 0; scanned < maxScans && added < maxNewSites; ++scanned) {
            if (learnWaterSite(other.knownWaterSites[index])) ++added;
            index = (index + 1) % sourceCount;
        }
        waterKnowledgeCursor = index;
        return added;
    }
    bool learnFoodSite(int site) {
        if (site < 0 || std::find(knownFoodSites.begin(), knownFoodSites.end(), site) != knownFoodSites.end() ||
            knownFoodSites.size() >= MAX_KNOWN_FOOD_SITES) return false;
        knownFoodSites.push_back(site);
        return true;
    }
    std::size_t absorbFoodKnowledge(const Survivor& other, std::size_t maxNewSites) {
        if (knownFoodSites.size() >= MAX_KNOWN_FOOD_SITES ||
            other.knownFoodSites.empty() || maxNewSites == 0) return 0;
        std::size_t added = 0;
        const std::size_t sourceCount = other.knownFoodSites.size();
        const std::size_t maxScans = std::min(sourceCount, maxNewSites * 8);
        std::size_t index = foodKnowledgeCursor % sourceCount;
        for (std::size_t scanned = 0; scanned < maxScans && added < maxNewSites; ++scanned) {
            if (learnFoodSite(other.knownFoodSites[index])) ++added;
            index = (index + 1) % sourceCount;
        }
        foodKnowledgeCursor = index;
        return added;
    }
    Bond* findBond(EntityId other) {
        auto it = std::lower_bound(bonds.begin(), bonds.end(), other,
            [](const Bond& bond, EntityId id) { return bond.other < id; });
        return it != bonds.end() && it->other == other ? &*it : nullptr;
    }
    const Bond* findBond(EntityId other) const {
        auto it = std::lower_bound(bonds.begin(), bonds.end(), other,
            [](const Bond& bond, EntityId id) { return bond.other < id; });
        return it != bonds.end() && it->other == other ? &*it : nullptr;
    }
    Bond& ensureBond(EntityId other, std::uint16_t flags = RelationshipAcquaintance,
                     bool* created = nullptr) {
        auto it = std::lower_bound(bonds.begin(), bonds.end(), other,
            [](const Bond& bond, EntityId id) { return bond.other < id; });
        if (it != bonds.end() && it->other == other) {
            it->flags |= flags;
            if (created) *created = false;
            return *it;
        }
        Bond bond;
        bond.other = other;
        bond.flags = flags;
        bond.familiarity = 0.02f;
        bond.closeness = 0.01f;
        const bool family = (flags & RelationshipFamily) != 0;
        bond.trust = family ? 0.82f : 0.42f;
        bond.respect = family ? 0.55f : 0.45f;
        bond.obligation = family ? 0.60f : 0.05f;
        it = bonds.insert(it, bond);
        if (created) *created = true;
        return *it;
    }
    float bondWith(EntityId other) const {
        const Bond* bond = findBond(other);
        return bond ? bond->closeness : 0.f;
    }
    float familiarityWith(EntityId other) const {
        const Bond* bond = findBond(other);
        return bond ? bond->familiarity : 0.f;
    }
    float trustWith(EntityId other) const {
        const Bond* bond = findBond(other);
        return bond ? bond->trust : 0.f;
    }
    bool hasRelationship(EntityId other, RelationshipFlag kind) const {
        const Bond* bond = findBond(other);
        return bond && (bond->flags & static_cast<std::uint16_t>(kind)) != 0;
    }
    bool establishRelationship(EntityId other, float strength, float initialTrust, std::uint16_t flags) {
        bool created = false;
        Bond& bond = ensureBond(other, flags, &created);
        if (created) {
            bond.familiarity = clamp01(strength);
            bond.closeness = clamp01(strength);
            bond.trust = clamp01(initialTrust);
            if ((flags & RelationshipFamily) != 0) bond.obligation = 0.72f;
        }
        return created;
    }
    void adjustTrust(EntityId other, float amount) {
        if (Bond* bond = findBond(other)) bond->trust = clamp01(bond->trust + amount);
    }
    void adjustResentment(EntityId other, float amount) {
        if (Bond* bond = findBond(other)) bond->resentment = clamp01(bond->resentment + amount);
    }
    void adjustFear(EntityId other, float amount) {
        if (Bond* bond = findBond(other)) bond->fear = clamp01(bond->fear + amount);
    }
    void adjustObligation(EntityId other, float amount) {
        if (Bond* bond = findBond(other)) bond->obligation = clamp01(bond->obligation + amount);
    }
    void adjustRespect(EntityId other, float amount) {
        if (Bond* bond = findBond(other)) bond->respect = clamp01(bond->respect + amount);
    }
    void strengthenBond(EntityId other, float amount) {
        Bond& bond = ensureBond(other);
        bond.closeness = clamp01(bond.closeness + amount);
        bond.familiarity = clamp01(bond.familiarity + amount * 0.25f);
    }
    bool recordContact(EntityId other, float elapsedSeconds, std::uint64_t now) {
        if (!findBond(other)) {
            constexpr std::uint16_t establishedTieFlags = RelationshipFamily | RelationshipFriend |
                RelationshipCoworker | RelationshipNeighbor | RelationshipClassmate |
                RelationshipPartner | RelationshipParent | RelationshipChild |
                RelationshipSibling | RelationshipRoommate | RelationshipRelative |
                RelationshipExtendedKin;
            std::size_t shallowAcquaintances = 0;
            for (const Bond& existing : bonds)
                if ((existing.flags & RelationshipAcquaintance) &&
                    !(existing.flags & establishedTieFlags)) ++shallowAcquaintances;
            // Dense schools, hospitals, and shelters can create huge numbers
            // of incidental pairings. Keep those edges sparse; established
            // family, class, coworker, and other ties are never displaced.
            if (shallowAcquaintances >= MAX_ACQUAINTANCE_ONLY_BONDS) return false;
        }
        bool created = false;
        Bond& bond = ensureBond(other, RelationshipAcquaintance, &created);
        const float seconds = std::max(0.f, elapsedSeconds);
        // Familiarity grows through repeated proximity; trust and closeness
        // require meaningful events such as aid, sharing, or keeping a promise.
        bond.familiarity = clamp01(bond.familiarity + seconds / (14.f * 86400.f));
        if (created) bond.formedSeconds = now;
        constexpr std::uint64_t interactionInterval = 10 * SECONDS_PER_MINUTE;
        if (bond.lastInteractionSeconds == 0 || now >= bond.lastInteractionSeconds + interactionInterval) {
            bond.lastInteractionSeconds = now == 0 ? 1 : now;
            if (bond.interactionCount < UINT32_MAX) ++bond.interactionCount;
        }
        return created;
    }
    void rememberWitnessedBite(EntityId victim, std::uint64_t seenSeconds) {
        if (!victim) return;
        for (BiteWitnessMemory& memory : witnessedBites) {
            if (memory.victim == victim) {
                memory.seenSeconds = seenSeconds;
                return;
            }
        }
        witnessedBites[nextWitnessedBite % witnessedBites.size()] = {victim, seenSeconds};
        nextWitnessedBite = static_cast<std::uint8_t>((nextWitnessedBite + 1) % witnessedBites.size());
    }
    bool witnessedBiteOf(EntityId victim, std::uint64_t now,
                         std::uint64_t maxAgeSeconds) const {
        for (const BiteWitnessMemory& memory : witnessedBites)
            if (memory.victim == victim && memory.seenSeconds <= now &&
                now - memory.seenSeconds <= maxAgeSeconds) return true;
        return false;
    }
    float sight() const { return 14.f + 22.f * t.awareness; } // meters
    float speed() const { return (0.9f + 0.5f * t.fitness) * (1.f - 0.4f * n.fatigue); } // meters/second
};

inline float evacuationDriveFor(const Survivor& survivor, float awareness) {
    float dutySkill = 0.f;
    switch (survivor.occupation) {
    case Occupation::Healthcare: dutySkill = survivor.skills[static_cast<int>(Skill::Medical)]; break;
    case Occupation::PublicSafety: dutySkill = survivor.skills[static_cast<int>(Skill::Security)]; break;
    case Occupation::Agriculture: dutySkill = survivor.skills[static_cast<int>(Skill::Farming)]; break;
    case Occupation::AnimalCare: dutySkill = survivor.skills[static_cast<int>(Skill::AnimalCare)]; break;
    case Occupation::Utilities: case Occupation::Repair:
        dutySkill = survivor.skills[static_cast<int>(Skill::Mechanical)]; break;
    default: break;
    }
    constexpr std::uint16_t confirmedEvidence =
        crisisEvidenceBit(CrisisEvidence::ZombieSeen) |
        crisisEvidenceBit(CrisisEvidence::ZombieHeard) |
        crisisEvidenceBit(CrisisEvidence::SymptomSeen) |
        crisisEvidenceBit(CrisisEvidence::BiteSeen) |
        crisisEvidenceBit(CrisisEvidence::Bitten) |
        crisisEvidenceBit(CrisisEvidence::SymptomsExperienced) |
        crisisEvidenceBit(CrisisEvidence::ReanimationSeen);
    // Social warnings raise awareness, but do not automatically make every
    // worker abandon their post. Direct evidence can drive a stronger response.
    const float evidenceConfidence = (survivor.outbreakEvidence & confirmedEvidence)
        ? 1.f : .55f;
    const float base = clamp01(awareness) * evidenceConfidence *
                       (.75f + .25f * survivor.t.caution) *
                       (1.20f - .40f * survivor.t.courage);
    const float duty = .40f * dutySkill * (.45f + .55f * survivor.t.empathy);
    return clamp01(base - duty);
}

// ======================= ZOMBIES =======================
enum class ZAction { Wander, Chase, Attack, Investigate, Hunt, Herd, COUNT };
constexpr int N_ZACTIONS = (int)ZAction::COUNT;
inline constexpr const char* ZACTION_NAME[N_ZACTIONS] = {
    "Wander", "Chase", "Attack", "Investigate", "Hunt", "Herd"};

enum class ZType { Walker, Runner, Brute, COUNT };
inline constexpr const char* ZTYPE_NAME[(int)ZType::COUNT] = {"Walker", "Runner", "Brute"};

struct ZTraits { float speed, sight, hearing, aggression, persistence, herd; }; // speed: m/s, sight: m

enum class WakeReason : std::uint8_t { Routine, Threat, Sound, Witness, Reanimation, COUNT };
inline constexpr int N_WAKE_REASONS = static_cast<int>(WakeReason::COUNT);
inline constexpr const char* WAKE_REASON_NAME[N_WAKE_REASONS] = {
    "routine", "threat", "sound", "witness", "reanimation"};

struct ScheduleMetrics {
    std::array<std::uint64_t, N_WAKE_REASONS> queued{};
    std::array<std::uint64_t, N_WAKE_REASONS> coalesced{};
    std::array<std::uint64_t, N_WAKE_REASONS> superseded{};
    std::uint64_t staleEventsDiscarded = 0;
    std::uint64_t queueCompactions = 0;
    std::size_t maxQueueDepth = 0;
};

struct PhaseTimings {
    std::uint64_t survivorStateNs = 0;
    std::uint64_t survivorDecisionNs = 0;
    std::uint64_t survivorResolveNs = 0;
    std::uint64_t zombieDecisionNs = 0;
    std::uint64_t zombieResolveNs = 0;
    std::uint64_t worldMaintenanceNs = 0;
};

struct Zombie {
    Vec pos; ZTraits t; ZType type = ZType::Walker;
    std::uint32_t id = 0;
    EntityId entity{};
    int buildingSite = -1;
    std::uint8_t floor = 0;
    float hp = 1.f, frenzy = 0.f;
    ZAction cur = ZAction::Wander;
    ZPercept actionPercept{};
    bool hasActionPercept = false;
    bool alive = true;
    float heading = 0.f;
    // --- memory: where I last saw prey ---
    Vec target; bool hasTarget = false; float targetAge = 1e9f;
    std::uint64_t lastAttackAttemptSeconds = 0;
    std::uint64_t lastGroanSeconds = 0;
    std::uint64_t lastSoundWakeSeconds = 0;
    std::uint64_t lastThreatWakeSeconds = 0;
    std::uint64_t lastUpdateSeconds = 0, nextUpdateSeconds = 0;
    std::uint32_t scheduleGeneration = 0;
};

// ======================= WORLD STUFF =======================
struct Loot {
    Vec pos; int stock = 0; // food portions; retained name for runner compatibility
    Vec entrancePos, stairwellPos;
    int id = -1;
    EntityId entity{};
    SiteType type = SiteType::Grocery;
    int medicalStock = 0, fuelStock = 0, toolStock = 0;
    int waterStock = 0; // potable water in one-liter units
    int waterCapacity = 0;
    int dailyWaterReplenishment = 0; // potable spring/well recharge in liters per day
    bool onMunicipalWater = false;   // household draws from the municipal reservoir (else private well)
    int supplyTargetStock = 0;       // normal-operations food stock this outlet is restocked toward
    std::array<int, 3> nearestOutlets{-1, -1, -1}; // closest grocery-type outlets for routine shopping
    int weaponStock = 0, ammunitionStock = 0, buildingMaterialStock = 0;
    int meleeStock = 0;              // knives, bats and axes (hardware, lumber, farm supply, ...)
    int seedStock = 0, feedStock = 0;
    float seedUseRemainder = 0.f, feedUseRemainder = 0.f;
    int livestock = 0;
    float dailyFoodProduction = 0.f;
    float foodProductionRemainder = 0.f;
    double staffedWorkSeconds = 0.0;
    int lastFoodClaimant = -1;
    std::uint64_t lastFoodClaimSeconds = 0, lastConflictSeconds = 0;
    int householdId = -1, capacity = 1, employees = 0;
    // 0 = doors open .. 1 = sealed. Raised by occupants (Action::Barricade) and
    // worn down by zombies at the door; zombies cannot enter until it is gone.
    float barricade = 0.f;
    std::uint8_t floorCount = 1;
    int bedCount = 0;
    int roadAccessSegmentId = -1;
    Vec roadAccessPos;
    float roadAccessDistanceM = 0.f;
    // Rendering/map geometry in local metric coordinates. These describe the
    // building footprint; farm acreage and parcel boundaries are separate.
    float footprintWidthM = 0.f, footprintDepthM = 0.f, rotationDeg = 0.f;
    std::string name;
};
struct Household {
    int id = -1, siteId = -1;
    std::vector<int> members;
    bool prepper = false;
    int headMember = -1;
};
struct Community { std::string name; Vec center; int population = 0; float radiusM = 0.f; };
struct RoadNode {
    std::uint32_t id = 0;
    Vec pos;
    std::uint16_t degree = 0;
};
struct Road {
    Vec a, b;
    std::uint8_t classId = 0; // 0 primary, 1 county arterial, 2 rural/local, 3 town street
    bool paved = true;
    std::uint32_t id = 0, nodeA = 0, nodeB = 0;
    float widthM = 6.f;
    std::uint8_t speedLimitKph = 40;
    std::string name;
};

// Static spatial index for road segments. Segments are inserted into every
// cell touched by their XY bounding box, so nearest-road queries only inspect
// a local ring before expanding or falling back to the complete network.
struct RoadSpatialGrid {
    float cellSize = 512.f;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells;

    static std::uint64_t key(int x, int y) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) |
               static_cast<std::uint32_t>(y);
    }
    void clear() { cells.clear(); }
    void build(const std::vector<Road>& roads, float size = 512.f) {
        cellSize = std::max(1.f, size);
        cells.clear();
        for (const Road& road : roads) {
            const int x0 = static_cast<int>(std::floor(std::min(road.a.x, road.b.x) / cellSize));
            const int x1 = static_cast<int>(std::floor(std::max(road.a.x, road.b.x) / cellSize));
            const int y0 = static_cast<int>(std::floor(std::min(road.a.y, road.b.y) / cellSize));
            const int y1 = static_cast<int>(std::floor(std::max(road.a.y, road.b.y) / cellSize));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    cells[key(x, y)].push_back(road.id);
        }
    }
    void appendRing(Vec pos, int ring, std::vector<std::uint32_t>& out) const {
        const int cx = static_cast<int>(std::floor(pos.x / cellSize));
        const int cy = static_cast<int>(std::floor(pos.y / cellSize));
        auto appendCell = [&](int x, int y) {
            const auto found = cells.find(key(x, y));
            if (found != cells.end()) out.insert(out.end(), found->second.begin(), found->second.end());
        };
        if (ring == 0) { appendCell(cx, cy); return; }
        const int minX = cx - ring, maxX = cx + ring;
        const int minY = cy - ring, maxY = cy + ring;
        for (int x = minX; x <= maxX; ++x) {
            appendCell(x, minY);
            appendCell(x, maxY);
        }
        for (int y = minY + 1; y < maxY; ++y) {
            appendCell(minX, y);
            appendCell(maxX, y);
        }
    }
    float distanceToOutside(Vec pos, int ring) const {
        const int cx = static_cast<int>(std::floor(pos.x / cellSize));
        const int cy = static_cast<int>(std::floor(pos.y / cellSize));
        const float x = pos.x / cellSize, y = pos.y / cellSize;
        return std::max(0.f, std::min({
            (x - static_cast<float>(cx - ring)) * cellSize,
            (static_cast<float>(cx + ring + 1) - x) * cellSize,
            (y - static_cast<float>(cy - ring)) * cellSize,
            (static_cast<float>(cy + ring + 1) - y) * cellSize}));
    }
};

struct Noise {
    Vec pos;
    float loud = 0.f;
    std::uint64_t expiresAt = 0;
    int activeSlot = -1;
    bool alive = true;
    bool zombie = false; // true when emitted by a zombie
    bool wokeSurvivors = false;
    bool wokeZombies = false;
    bool urgent = false; // only sharp/loud events cause immediate scheduler interrupts
    int buildingSite = -1;
    std::uint8_t floor = 0;
};
struct Turning {
    Vec pos; float fitness; int timer; bool infected = true;
    int buildingSite = -1;
    std::uint8_t floor = 0;
    EntityId deceased{};
}; // infected dead rise; ordinary deaths do not

struct AgentEvent {
    std::uint64_t due = 0;
    std::uint32_t index = 0, generation = 0;
};
struct LaterAgentEvent {
    bool operator()(const AgentEvent& a, const AgentEvent& b) const {
        return a.due != b.due ? a.due > b.due : a.index > b.index;
    }
};
struct NoiseExpiryEvent { std::uint64_t due = 0; std::uint32_t index = 0; };
struct LaterNoiseExpiryEvent {
    bool operator()(const NoiseExpiryEvent& a, const NoiseExpiryEvent& b) const {
        return a.due != b.due ? a.due > b.due : a.index > b.index;
    }
};

struct SpatialGrid {
    float cellSize = 64.f, cellSizeZ = 8.f;
    std::unordered_map<std::int64_t, std::vector<int>> cells;
    static std::int64_t key(int x, int y, int z) {
        // Signed cell coordinates are packed into a 64-bit sparse key. The
        // county and nearby vertical range stay well inside these bit widths.
        const std::uint64_t ux = static_cast<std::uint32_t>(x) & 0x1fffffULL;
        const std::uint64_t uy = static_cast<std::uint32_t>(y) & 0x1fffffULL;
        const std::uint64_t uz = static_cast<std::uint32_t>(z) & 0x3fffffULL;
        return static_cast<std::int64_t>((ux << 43) | (uy << 22) | uz);
    }
    std::int64_t cellOf(Vec p) const {
        return key(static_cast<int>(std::floor(p.x / cellSize)),
                   static_cast<int>(std::floor(p.y / cellSize)),
                   static_cast<int>(std::floor(p.z / cellSizeZ)));
    }
    void clear() { cells.clear(); cellKeys.clear(); cellSlots.clear(); indexed.clear(); }
    template<class T> void build(const std::vector<T>& values, float size = 64.f, float verticalSize = 8.f) {
        cellSize = size;
        cellSizeZ = verticalSize;
        cells.clear();
        cellKeys.assign(values.size(), 0);
        cellSlots.assign(values.size(), 0);
        indexed.assign(values.size(), 0);
        for (int i = 0; i < static_cast<int>(values.size()); ++i) {
            if constexpr (alive_member<T>::value) { if (!values[i].alive) continue; }
            const std::int64_t cell = cellOf(values[i].pos);
            auto& bucket = cells[cell];
            cellSlots[i] = bucket.size();
            bucket.push_back(i);
            cellKeys[i] = cell; indexed[i] = 1;
        }
    }
    void update(int index, Vec pos, bool alive) {
        if (index < 0) return;
        const size_t id = static_cast<size_t>(index);
        if (id >= cellKeys.size()) {
            cellKeys.resize(id + 1, 0);
            cellSlots.resize(id + 1, 0);
            indexed.resize(id + 1, 0);
        }
        const std::int64_t next = cellOf(pos);
        if (indexed[id] && alive && cellKeys[id] == next) return;
        if (indexed[id]) {
            auto it = cells.find(cellKeys[id]);
            if (it != cells.end()) {
                auto& bucket = it->second;
                const size_t slot = cellSlots[id];
                if (slot < bucket.size() && bucket[slot] == index) {
                    const int moved = bucket.back();
                    bucket[slot] = moved;
                    bucket.pop_back();
                    if (moved != index) cellSlots[static_cast<size_t>(moved)] = slot;
                }
                if (bucket.empty()) cells.erase(it);
            }
            indexed[id] = 0;
        }
        if (alive) {
            auto& bucket = cells[next];
            cellSlots[id] = bucket.size();
            bucket.push_back(index);
            cellKeys[id] = next;
            indexed[id] = 1;
        }
    }
    template<class Fn>
    void forEach(Vec p, float radius, float verticalRadius, Fn&& fn) const {
        const int x0 = static_cast<int>(std::floor((p.x - radius) / cellSize));
        const int y0 = static_cast<int>(std::floor((p.y - radius) / cellSize));
        const int x1 = static_cast<int>(std::floor((p.x + radius) / cellSize));
        const int y1 = static_cast<int>(std::floor((p.y + radius) / cellSize));
        const int z0 = static_cast<int>(std::floor((p.z - verticalRadius) / cellSizeZ));
        const int z1 = static_cast<int>(std::floor((p.z + verticalRadius) / cellSizeZ));
        for (int z = z0; z <= z1; ++z) for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            auto it = cells.find(key(x, y, z));
            if (it != cells.end()) for (int index : it->second) fn(index);
        }
    }
    std::vector<int> query(Vec p, float radius, float verticalRadius) const {
        std::vector<int> out;
        forEach(p, radius, verticalRadius, [&](int index) { out.push_back(index); });
        return out;
    }
private:
    std::vector<std::int64_t> cellKeys;
    std::vector<size_t> cellSlots;
    std::vector<std::uint8_t> indexed;
    template<class T, class = void> struct alive_member : std::false_type {};
    template<class T> struct alive_member<T, std::void_t<decltype(std::declval<T>().alive)>> : std::true_type {};
};


// Normal-life supply chain. Water and food move through the county as flows
// (utility treatment and distribution, farm shipments, imports, warehouse to
// store deliveries, household shopping) whose capacity depends on how many
// workers in the relevant occupations are still attending work. Nothing here
// creates stock except treatment/wells (water) and farms/imports (food), and
// both are added to the same production counters the resource ledgers use.
struct SupplyChain {
    bool enabled = false;
    std::uint64_t nextTickSeconds = 0;
    std::uint64_t lastTickSeconds = 0;
    int waterWorksSite = -1;
    int reservoirCapacity = 0;
    std::vector<int> outletSites, warehouseSites, farmSites, municipalHomes, wellHomes;
    std::array<int, N_OCCUPATIONS> baselineStaff{};
    std::array<int, N_OCCUPATIONS> attendingStaff{};
    std::vector<int> attendingAtSite;
    std::vector<int> baselineAtSite;
    float utilityStaffing = 1.f;   // attending / baseline Utilities workers
    float transportStaffing = 1.f; // Transportation workers (trucking, warehouses)
    float retailStaffing = 1.f;
    float gridPower = 1.f;         // 0..1; decays when operators are missing
    float importMealsPerPersonDay = 2.0f;
    float waterBufferDays = 2.f;   // tap buffer kept in each connected home
    float shoppingTripChancePerTick = .30f;
    int shoppingTargetDays = 7, shoppingTriggerDays = 3;
    std::uint64_t tapWaterDelivered = 0, wellWaterDrawn = 0, waterTreated = 0;
    std::uint64_t foodImported = 0, foodFarmShipped = 0, foodStoreDelivered = 0;
    std::uint64_t foodShopped = 0, shoppingTrips = 0;
    std::uint64_t shoppingBlockedNoShopper = 0, shoppingBlockedNoStock = 0;
    std::uint64_t ticks = 0;
};
struct World {
    std::vector<Survivor> sv;
    std::vector<Zombie> zb;
    std::vector<Loot> loot;
    std::vector<Noise> noises;
    std::vector<Turning> turning;
    std::vector<Household> households;
    std::vector<Community> communities;
    std::vector<RoadNode> roadNodes;
    std::vector<Road> roads;
    RoadSpatialGrid roadGrid;
    std::size_t roadRouteNodeCount = 0;
    std::vector<float> roadRouteDistance;
    std::vector<std::uint16_t> roadNextNode, roadNextSegment;
    EntityRegistry entities;
    SpatialGrid survivorGrid, zombieGrid, siteGrid, noiseGrid, scentGrid;
    bool noiseGridInitialized = false;
    std::mt19937 rng;
    std::uint64_t seed = 1337;
    std::uint64_t simSeconds = 0; // elapsed simulated seconds; step() advances to the next event
    SupplyChain supply;
    // A delayed outbreak lets the county run normally before index cases are seeded.
    bool outbreakPending = false;
    std::uint64_t outbreakStartSeconds = UINT64_MAX;
    GroundZeroOrigin pendingOrigin = GroundZeroOrigin::Hospital;
    int pendingIndexCases = 0;
    std::uint64_t backgroundIntervalSeconds = SECONDS_PER_HOUR;
    bool schedulerInitialized = false;
    std::priority_queue<AgentEvent, std::vector<AgentEvent>, LaterAgentEvent> survivorEvents, zombieEvents;
    std::vector<std::uint32_t> activeNoiseIndices;
    std::vector<std::uint32_t> pendingZombieWakeNoiseIndices;
    std::vector<std::uint32_t> pendingSurvivorWakeNoiseIndices;
    // Scratch list of actual connected bites resolved at the current sim time.
    // Each record is (survivor index, zombie index), used to audit pile-ons.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> biteActorsThisStep;
    std::priority_queue<NoiseExpiryEvent, std::vector<NoiseExpiryEvent>, LaterNoiseExpiryEvent> noiseExpiryEvents;
    std::uint64_t nextNoisePruneSeconds = 0;
    ScheduleMetrics survivorScheduleMetrics, zombieScheduleMetrics;
    PhaseTimings phaseTimings;
    long kills = 0;
    std::uint64_t survivorZombieHits = 0;
    CombatMetrics combat;
    ShelterMetrics shelter;
    std::array<std::uint64_t, static_cast<int>(Survivor::DeathCause::COUNT)> survivorDeaths{};
    std::uint64_t foodCollected = 0;
    std::uint64_t foodEaten = 0;
    std::uint64_t foodShared = 0;
    std::uint64_t waterCollected = 0;
    std::uint64_t waterDrunk = 0;
    std::uint64_t waterProduced = 0;
    std::uint64_t waterDrunkFromCarry = 0, waterDrunkAtHome = 0, waterDrunkAtSite = 0;
    std::uint64_t farmSeedsCollected = 0, farmFeedCollected = 0;
    std::uint64_t farmSeedsDelivered = 0, farmFeedDelivered = 0;
    std::uint64_t medicalItemsScavenged = 0, toolsScavenged = 0;
    std::uint64_t weaponsScavenged = 0, ammunitionScavenged = 0, meleeWeaponsScavenged = 0,
                  meleeWeaponsBroken = 0;
    std::uint64_t foodEatenFromCarry = 0, foodEatenAtHome = 0, foodEatenAtPublicSite = 0;
    std::uint64_t foodRestockPlansStarted = 0, foodRestockPlansFailed = 0;
    std::uint64_t foodProduced = 0;
    std::uint64_t farmFoodProduced = 0;
    std::uint64_t farmVolunteerAssignments = 0, farmVolunteerWorkSeconds = 0;
    std::uint64_t farmSeedUnitsConsumed = 0, farmFeedUnitsConsumed = 0;
    std::uint64_t workplaceMedicalTreatments = 0;
    std::array<std::uint64_t, N_OCCUPATIONS> workSecondsByOccupation{};
    std::uint64_t studySeconds = 0;
    std::uint64_t infections = 0, bites = 0, biteInfections = 0, biteFailedRolls = 0,
                  repeatBiteAttempts = 0, reanimations = 0, resourceConflicts = 0,
                  postMortemTurns = 0;
    std::uint64_t survivorThinkEvents = 0, zombieThinkEvents = 0;
    std::uint64_t knowledgeShareCalls = 0, knowledgeItemsTransferred = 0;
    std::uint64_t contactRelationshipsFormed = 0;
    std::uint64_t crisisRumorTransmissions = 0, crisisStateTransitions = 0;
    std::uint64_t crisisEvidenceEvents = 0;
    std::uint64_t crisisFactsLearned = 0, crisisFactRumors = 0;
    std::uint64_t crisisFactCorroborations = 0, crisisFactConfirmations = 0;
    std::uint64_t crisisEvacuationsStarted = 0, crisisEvacuationsCompleted = 0,
                  crisisEvacuationsAbandoned = 0;
    std::uint64_t roadRouteCalls = 0, roadRouteFallbacks = 0;
    std::uint64_t roadAttachProjectionTests = 0, roadTravelProjectionTests = 0;
    std::uint64_t roadAttachFullScans = 0, roadTravelFullScans = 0;
    double roadTravelDistanceM = 0.0, roadAccessDistanceM = 0.0;
    std::array<std::uint64_t, N_ACTIONS> survivorUpdatesByAction{};
    std::array<std::uint64_t, N_ZACTIONS> zombieUpdatesByAction{};
    std::uint64_t noisesEmitted = 0, peakLiveNoises = 0, noiseGridBuilds = 0;
    std::uint64_t buildingEntries = 0, buildingExits = 0, stairFloorChanges = 0;
    int initialInfectionCount = 0;
    int patientZero = -1;
    bool countyScenario = false;
    std::uint64_t startingPopulation = 0;
    std::array<long, N_ACTIONS> actionTicks{};
    std::array<long, N_ZACTIONS> zActionTicks{};
    std::array<ActionCounters, N_ACTIONS> survivorActionOutcomes{};
    std::array<ActionCounters, N_ZACTIONS> zombieActionOutcomes{};

    enum class EventKind : std::uint8_t {
        BiteAttempt, InfectionStarted, SymptomsStarted, SurvivorDied,
        ZombieReanimated, RelationshipFormed, AidGiven, FoodShared, ResourceConflict,
        IndexCaseSeeded, WaterCollected, WaterDrunk,
        SeedCollected, FeedCollected, SeedDelivered, FeedDelivered,
        CrisisStateChanged, OutbreakEvidenceGained, OutbreakFactLearned,
        OutbreakFactRumored, OutbreakFactCorroborated, OutbreakFactConfirmed, CrisisEvacuationStarted,
        CrisisEvacuationCompleted, CommunityFarmWorkStarted,
        ShelterSought, ShelterReached, BarricadeRaised, BarricadeBreached, COUNT
    };
    inline static constexpr const char* EVENT_KIND_NAME[static_cast<int>(EventKind::COUNT)] = {
        "bite_attempt", "infection_started", "symptoms_started", "survivor_died",
        "zombie_reanimated", "relationship_formed", "aid_given", "food_shared",
        "resource_conflict", "index_case_seeded", "water_collected", "water_drunk",
        "seed_collected", "feed_collected", "seed_delivered", "feed_delivered",
        "crisis_state_changed", "outbreak_evidence_gained", "outbreak_fact_learned",
        "outbreak_fact_rumored", "outbreak_fact_corroborated", "outbreak_fact_confirmed", "crisis_evacuation_started",
        "crisis_evacuation_completed", "community_farm_work_started",
        "shelter_sought", "shelter_reached", "barricade_raised", "barricade_breached"};
    struct Event {
        std::uint64_t sequence = 0;
        std::uint64_t simSeconds = 0;
        EventKind kind = EventKind::BiteAttempt;
        EntityId actor{}, target{};
        Vec pos{};
        float value = 0.f;
        std::uint8_t detail = 0;
    };
    static constexpr std::size_t EVENT_HISTORY_CAPACITY = 32768;
    std::vector<Event> eventHistory;
    std::ostream* eventStream = nullptr; // optional live JSONL sink, owned by the runner
    std::size_t eventHistoryNext = 0;
    std::uint64_t eventSequence = 0, totalEventsRecorded = 0;

    float rnd(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }
    float rnd01() { return rnd(0.f, 1.f); }
    float randomFor(std::uint64_t entity, std::uint64_t time, std::uint64_t stream) const {
        std::uint64_t x = seed ^ (entity * 0x9e3779b97f4a7c15ULL) ^
                          (time * 0xbf58476d1ce4e5b9ULL) ^ (stream * 0x94d049bb133111ebULL);
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x ^= x >> 31;
        return static_cast<float>((x >> 40) * (1.0 / 16777216.0));
    }
    EntityId registerEntity(EntityKind kind, std::size_t componentIndex) {
        const EntityId id = entities.create(kind, static_cast<std::uint32_t>(componentIndex));
        if (eventStream) {
            *eventStream << "{\"record\":\"entity\",\"id\":" << id.value
                         << ",\"kind\":\"" << ENTITY_KIND_NAME[static_cast<int>(kind)]
                         << "\",\"component_index\":" << componentIndex << "}\n";
        }
        return id;
    }
    void recordEvent(EventKind kind, EntityId actor, EntityId target, Vec pos, float value = 0.f,
                     std::uint8_t detail = 0) {
        Event event{++eventSequence, simSeconds, kind, actor, target, pos, value, detail};
        if (eventHistory.size() < EVENT_HISTORY_CAPACITY) {
            eventHistory.push_back(event);
            eventHistoryNext = eventHistory.size() % EVENT_HISTORY_CAPACITY;
        } else {
            eventHistory[eventHistoryNext] = event;
            eventHistoryNext = (eventHistoryNext + 1) % EVENT_HISTORY_CAPACITY;
        }
        ++totalEventsRecorded;
        if (eventStream) {
            *eventStream << "{\"record\":\"event\",\"seq\":" << event.sequence
                         << ",\"time\":" << event.simSeconds
                         << ",\"type\":\"" << EVENT_KIND_NAME[static_cast<int>(event.kind)]
                         << "\",\"actor\":" << event.actor.value
                         << ",\"target\":" << event.target.value
                         << ",\"x\":" << event.pos.x << ",\"y\":" << event.pos.y
                         << ",\"z\":" << event.pos.z << ",\"value\":" << event.value
                         << ",\"detail\":" << static_cast<unsigned>(event.detail) << "}\n";
        }
    }
    const Event* recentEvent(std::size_t chronologicalIndex) const {
        if (chronologicalIndex >= eventHistory.size()) return nullptr;
        const std::size_t oldest = eventHistory.size() == EVENT_HISTORY_CAPACITY
            ? eventHistoryNext : 0;
        return &eventHistory[(oldest + chronologicalIndex) % eventHistory.size()];
    }
    void scheduleSurvivor(std::uint32_t index, std::uint64_t due,
                          WakeReason reason = WakeReason::Routine) {
        if (index >= sv.size() || !sv[index].alive) return;
        Survivor& s = sv[index];
        ScheduleMetrics& metrics = survivorScheduleMetrics;
        const std::size_t reasonIndex = static_cast<std::size_t>(reason);
        if (s.nextUpdateSeconds && due >= s.nextUpdateSeconds) {
            ++metrics.coalesced[reasonIndex];
            return;
        }
        if (s.nextUpdateSeconds) ++metrics.superseded[reasonIndex];
        s.nextUpdateSeconds = due; ++s.scheduleGeneration;
        survivorEvents.push({due, index, s.scheduleGeneration});
        ++metrics.queued[reasonIndex];
        metrics.maxQueueDepth = std::max(metrics.maxQueueDepth, survivorEvents.size());
    }
    void scheduleZombie(std::uint32_t index, std::uint64_t due,
                        WakeReason reason = WakeReason::Routine) {
        if (index >= zb.size() || !zb[index].alive) return;
        Zombie& z = zb[index];
        ScheduleMetrics& metrics = zombieScheduleMetrics;
        const std::size_t reasonIndex = static_cast<std::size_t>(reason);
        if (z.nextUpdateSeconds && due >= z.nextUpdateSeconds) {
            ++metrics.coalesced[reasonIndex];
            return;
        }
        if (z.nextUpdateSeconds) ++metrics.superseded[reasonIndex];
        z.nextUpdateSeconds = due; ++z.scheduleGeneration;
        zombieEvents.push({due, index, z.scheduleGeneration});
        ++metrics.queued[reasonIndex];
        metrics.maxQueueDepth = std::max(metrics.maxQueueDepth, zombieEvents.size());
    }
    std::uint64_t dayNumber() const { return simSeconds / SECONDS_PER_DAY; }
    std::uint64_t secondsIntoDay() const { return simSeconds % SECONDS_PER_DAY; }
    unsigned hourOfDay() const { return static_cast<unsigned>(secondsIntoDay() / SECONDS_PER_HOUR); }
    unsigned minuteOfHour() const {
        return static_cast<unsigned>((secondsIntoDay() % SECONDS_PER_HOUR) / SECONDS_PER_MINUTE);
    }
    float daylight() const { return daylightAt(secondsIntoDay()); }
    DayPhase dayPhase() const { return dayPhaseAt(secondsIntoDay()); }
    void emit(Vec p, float loud, bool zombie, int buildingSite = -1, std::uint8_t floor = 0) {
        const auto noiseIndex = static_cast<std::uint32_t>(noises.size());
        Noise noise;
        noise.pos = p;
        noise.loud = loud;
        noise.expiresAt = simSeconds + 7;
        noise.activeSlot = static_cast<int>(activeNoiseIndices.size());
        noise.alive = true;
        noise.zombie = zombie;
        noise.urgent = loud >= 0.8f;
        noise.buildingSite = buildingSite;
        noise.floor = floor;
        noises.push_back(noise);
        activeNoiseIndices.push_back(noiseIndex);
        if (noise.urgent) {
            if (zombie) pendingSurvivorWakeNoiseIndices.push_back(noiseIndex);
            else pendingZombieWakeNoiseIndices.push_back(noiseIndex);
        }
        noiseExpiryEvents.push({noise.expiresAt, noiseIndex});
        if (noiseGridInitialized) noiseGrid.update(static_cast<int>(noiseIndex), p, true);
        ++noisesEmitted;
        peakLiveNoises = std::max<std::uint64_t>(peakLiveNoises, activeNoiseIndices.size());
        if (nextNoisePruneSeconds == 0 || noise.expiresAt < nextNoisePruneSeconds)
            nextNoisePruneSeconds = noise.expiresAt;
    }
    void expireNoises(std::uint64_t now) {
        while (!noiseExpiryEvents.empty() && noiseExpiryEvents.top().due <= now) {
            const NoiseExpiryEvent event = noiseExpiryEvents.top();
            noiseExpiryEvents.pop();
            if (event.index >= noises.size()) continue;
            Noise& noise = noises[event.index];
            if (!noise.alive || noise.expiresAt != event.due) continue;
            noiseGrid.update(static_cast<int>(event.index), noise.pos, false);
            const int slot = noise.activeSlot;
            if (slot >= 0 && static_cast<std::size_t>(slot) < activeNoiseIndices.size()) {
                const std::uint32_t moved = activeNoiseIndices.back();
                activeNoiseIndices[static_cast<std::size_t>(slot)] = moved;
                activeNoiseIndices.pop_back();
                if (moved != event.index) noises[moved].activeSlot = slot;
            }
            noise.alive = false;
            noise.activeSlot = -1;
        }
        nextNoisePruneSeconds = noiseExpiryEvents.empty() ? 0 : noiseExpiryEvents.top().due;

        // Keep tombstones bounded. Compaction is rare and is the only time a
        // full noise-grid rebuild is needed after initial construction.
        if (noises.size() > 250000 &&
            noises.size() > activeNoiseIndices.size() * 8 + 100000) {
            std::vector<Noise> compacted;
            compacted.reserve(activeNoiseIndices.size());
            for (const std::uint32_t oldIndex : activeNoiseIndices) {
                Noise noise = noises[oldIndex];
                noise.activeSlot = static_cast<int>(compacted.size());
                compacted.push_back(noise);
            }
            noises.swap(compacted);
            activeNoiseIndices.resize(noises.size());
            noiseExpiryEvents = {};
            for (std::uint32_t i = 0; i < noises.size(); ++i) {
                activeNoiseIndices[i] = i;
                noiseExpiryEvents.push({noises[i].expiresAt, i});
            }
            noiseGrid.build(noises, 64.f);
            noiseGridInitialized = true;
            ++noiseGridBuilds;
            nextNoisePruneSeconds = noiseExpiryEvents.empty() ? 0 : noiseExpiryEvents.top().due;
        }
    }
};

inline void recordOutbreakEvidence(World& world, Survivor& survivor,
                                   std::uint16_t evidence, EntityId source = {}) {
    const std::uint16_t novel = evidence & static_cast<std::uint16_t>(~survivor.outbreakEvidence);
    if (novel == 0) return;
    survivor.outbreakEvidence |= novel;
    std::uint16_t remaining = novel;
    std::uint32_t newClasses = 0;
    while (remaining != 0) {
        newClasses += remaining & 1u;
        remaining >>= 1;
    }
    survivor.outbreakEvidenceCount = newClasses > UINT32_MAX - survivor.outbreakEvidenceCount
        ? UINT32_MAX : survivor.outbreakEvidenceCount + newClasses;
    survivor.lastOutbreakEvidenceSeconds = world.simSeconds;
    survivor.lastOutbreakEvidenceSource = source;
    ++world.crisisEvidenceEvents;
    world.recordEvent(World::EventKind::OutbreakEvidenceGained, survivor.entity, source,
                      survivor.pos, static_cast<float>(novel));
}

inline bool recordOutbreakFact(World& world, Survivor& survivor, OutbreakFact fact,
                               EntityId source = {}) {
    const std::size_t index = static_cast<std::size_t>(fact);
    if (index >= N_OUTBREAK_FACTS) return false;
    const std::uint8_t bit = OUTBREAK_FACT_BITS[index];
    if (survivor.outbreakKnowledge & bit) return false;
    survivor.outbreakKnowledge |= bit;
    survivor.outbreakKnowledgeSources[index] = source;
    survivor.outbreakFactConfidence[index] = 1.f;
    ++world.crisisFactsLearned;
    world.recordEvent(World::EventKind::OutbreakFactLearned, survivor.entity, source,
                      survivor.pos, 1.f, static_cast<std::uint8_t>(index));
    const EntityId informant = survivor.outbreakRumorSources[index];
    if ((survivor.outbreakRumors & bit) && informant && informant != survivor.entity) {
        // A trusted, later-verified warning earns a small relationship gain.
        survivor.adjustTrust(informant, .04f);
        survivor.adjustRespect(informant, .03f);
        ++world.crisisFactConfirmations;
        world.recordEvent(World::EventKind::OutbreakFactConfirmed, survivor.entity,
                          informant, survivor.pos, 1.f, static_cast<std::uint8_t>(index));
    }
    return true;
}

inline bool recordOutbreakRumor(World& world, Survivor& receiver, OutbreakFact fact,
                                EntityId source, EntityId lineageSource,
                                float confidence = .5f) {
    const std::size_t index = static_cast<std::size_t>(fact);
    if (index >= N_OUTBREAK_FACTS || !source) return false;
    const std::uint8_t bit = OUTBREAK_FACT_BITS[index];
    if ((receiver.outbreakKnowledge | receiver.outbreakRumors) & bit) return false;
    receiver.outbreakRumors |= bit;
    receiver.outbreakRumorSources[index] = source;
    receiver.outbreakRumorLineageSources[index] = lineageSource ? lineageSource : source;
    receiver.outbreakFactConfidence[index] = clamp01(confidence);
    ++world.crisisFactRumors;
    world.recordEvent(World::EventKind::OutbreakFactRumored, receiver.entity, source,
                      receiver.pos, receiver.outbreakFactConfidence[index],
                      static_cast<std::uint8_t>(index));
    return true;
}

inline bool recordOutbreakRumorCorroboration(World& world, Survivor& receiver,
                                             OutbreakFact fact, EntityId messenger,
                                             EntityId lineageSource,
                                             float sourceConfidence, float credibility) {
    const std::size_t index = static_cast<std::size_t>(fact);
    if (index >= N_OUTBREAK_FACTS || !messenger || !lineageSource) return false;
    const std::uint8_t bit = OUTBREAK_FACT_BITS[index];
    if (!(receiver.outbreakRumors & bit) || (receiver.outbreakKnowledge & bit)) return false;
    if (receiver.outbreakRumorLineageSources[index] == lineageSource) return false;

    std::uint8_t& count = receiver.outbreakRumorCorroborationCounts[index];
    auto& corroborators = receiver.outbreakRumorCorroborators[index];
    for (std::uint8_t i = 0; i < count; ++i)
        if (corroborators[i] == lineageSource) return false;
    if (count >= corroborators.size()) return false;

    corroborators[count++] = lineageSource;
    const float oldConfidence = clamp01(receiver.outbreakFactConfidence[index]);
    const float independentEvidence = .55f * clamp01(sourceConfidence);
    const float updatedConfidence = std::min(.95f,
        1.f - (1.f - oldConfidence) * (1.f - independentEvidence));
    receiver.outbreakFactConfidence[index] = std::max(oldConfidence, updatedConfidence);
    receiver.adjustTrust(messenger, .008f * clamp01(credibility));
    receiver.adjustRespect(messenger, .004f * clamp01(credibility));
    ++world.crisisFactCorroborations;
    world.recordEvent(World::EventKind::OutbreakFactCorroborated, receiver.entity,
                      messenger, receiver.pos, receiver.outbreakFactConfidence[index],
                      static_cast<std::uint8_t>(index));
    return true;
}

inline const Loot* assignedFarm(const World& world, const Survivor& survivor) {
    if (survivor.workSite < 0 || survivor.workSite >= static_cast<int>(world.loot.size()))
        return nullptr;
    const Loot& site = world.loot[survivor.workSite];
    return site.type == SiteType::Farm || site.type == SiteType::PoultryFarm ? &site : nullptr;
}

inline bool needsFarmSeedRestock(const World& world, const Survivor& survivor) {
    const Loot* farm = assignedFarm(world, survivor);
    if (!farm || farm->type != SiteType::Farm || survivor.seedItems >= FARM_SEED_CARRY_CAP / 2)
        return false;
    const float reserve = std::max(1.f, farm->dailyFoodProduction * 1.30f *
                                         FARM_RESTOCK_RESERVE_SHIFTS /
                                         FARM_SEED_MEALS_PER_UNIT);
    return static_cast<float>(farm->seedStock) <= reserve;
}

inline bool needsFarmFeedRestock(const World& world, const Survivor& survivor) {
    const Loot* farm = assignedFarm(world, survivor);
    if (!farm || farm->type != SiteType::PoultryFarm || farm->livestock <= 0 ||
        survivor.feedItems >= FARM_FEED_CARRY_CAP / 2)
        return false;
    const float reserve = farm->dailyFoodProduction * 1.30f *
                          POULTRY_FEED_UNITS_PER_MEAL * FARM_RESTOCK_RESERVE_SHIFTS;
    return static_cast<float>(farm->feedStock) <= reserve;
}

inline bool farmNeedsInputRestock(const World& world, const Survivor& survivor) {
    return needsFarmSeedRestock(world, survivor) || needsFarmFeedRestock(world, survivor);
}

inline bool farmSupplierForWorker(const World& world, const Survivor& survivor,
                                  const Loot& supplier) {
    const Loot* farm = assignedFarm(world, survivor);
    if (!farm) return false;
    if (farm->type == SiteType::Farm)
        return supplier.type == SiteType::FarmSupply && supplier.seedStock > 0;
    return supplier.type == SiteType::FeedStore && supplier.feedStock > 0;
}
