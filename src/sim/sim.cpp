#include "sim/sim.h"
#include "sim/shelter.h"
#include "sim/supply.h"
#include "ai/brain.h"
#include "ai/perception.h"
#include "sim/actions.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {
template<std::size_t N>
void recordOutcome(std::array<ActionCounters, N>& counters, std::size_t action, ActionOutcome outcome) {
    if (action >= N) return;
    ActionCounters& stats = counters[action];
    ++stats.invocations;
    ++stats.outcomes[static_cast<std::size_t>(outcome)];
}

void updateCrisisState(World& w, Survivor& survivor) {
    const CrisisState next = crisisStateFor(survivor.outbreakAwareness);
    if (next == survivor.crisisState) return;
    survivor.crisisState = next;
    ++w.crisisStateTransitions;
    w.recordEvent(World::EventKind::CrisisStateChanged, survivor.entity, {}, survivor.pos,
                  static_cast<float>(static_cast<std::uint8_t>(next)));
}

bool needsFoodRestock(const World& w, const Survivor& s) {
    const int homeStock = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size())
        ? w.loot[s.homeSite].stock : 0;
    int householdSize = 1;
    if (s.householdId >= 0 && s.householdId < static_cast<int>(w.households.size()))
        householdSize = std::max(1, static_cast<int>(w.households[s.householdId].members.size()));
    const int threshold = std::max(6, householdSize * 3);
    const bool householdFoodAccessible = s.homeSite >= 0 &&
        s.homeSite < static_cast<int>(w.loot.size()) && homeStock > 0 &&
        dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f;
    // Being away from home alone is not a reason to send someone shopping:
    // workers should use their carried meal and households restock when their
    // shared pantry is low. A genuinely hungry person can still seek food.
    return s.food == 0 && !householdFoodAccessible &&
           (s.n.hunger >= .60f || homeStock <= threshold);
}

template<class Queue, class People>
std::vector<std::uint32_t> dueAgents(Queue& events, People& people, std::uint64_t now,
                                     ScheduleMetrics& metrics) {
    std::vector<std::uint32_t> due;
    while (!events.empty() && events.top().due <= now) {
        const AgentEvent event = events.top();
        events.pop();
        if (event.index >= people.size()) {
            ++metrics.staleEventsDiscarded;
            continue;
        }
        auto& person = people[event.index];
        if (!person.alive || event.generation != person.scheduleGeneration ||
            event.due != person.nextUpdateSeconds) {
            ++metrics.staleEventsDiscarded;
            continue;
        }
        person.nextUpdateSeconds = 0;
        due.push_back(event.index);
    }
    std::sort(due.begin(), due.end());
    return due;
}

template<class Queue, class People>
std::uint64_t nextValidEvent(Queue& events, People& people, ScheduleMetrics& metrics) {
    while (!events.empty()) {
        const AgentEvent& event = events.top();
        if (event.index < people.size()) {
            const auto& person = people[event.index];
            if (person.alive && event.generation == person.scheduleGeneration &&
                event.due == person.nextUpdateSeconds) return event.due;
        }
        events.pop();
        ++metrics.staleEventsDiscarded;
    }
    return UINT64_MAX;
}

std::uint64_t nextShiftBoundary(const World& w, const Survivor& s) {
    if (s.crisisEvacuating ||
        (s.lifeStatus != LifeStatus::Employed && s.lifeStatus != LifeStatus::Student) || s.workSite < 0)
        return UINT64_MAX;
    const std::uint64_t now = w.simSeconds;
    const std::uint64_t dayStart = now - w.secondsIntoDay();
    const std::uint64_t starts = dayStart + s.shiftStartHour * SECONDS_PER_HOUR;
    const std::uint64_t ends = dayStart + s.shiftEndHour * SECONDS_PER_HOUR;
    std::uint64_t next = UINT64_MAX;
    if (starts > now) next = std::min(next, starts);
    if (ends > now) next = std::min(next, ends);
    if (s.nightShift) {
        const std::uint64_t midnight = dayStart + SECONDS_PER_DAY;
        if (midnight > now) next = std::min(next, midnight);
    }
    return next;
}

std::uint64_t survivorCadence(const World& w, const Survivor& s, const Percept& p) {
    const std::uint64_t routine = std::max<std::uint64_t>(60, w.backgroundIntervalSeconds);
    std::uint64_t cadence = routine;
    if (p.zombieClose && s.cur == Action::Flee)
        // Flee movement is integrated over dt. A three-second close-threat
        // step stays shorter than the zombie's eight-second bite recovery and
        // avoids rethinking every second while running away.
        cadence = 3;
    else if (p.zombieClose)
        cadence = 1;
    else if (p.zIdx >= 0 && p.zombieDistance < 15.f)
        // Tactical pursuit can integrate several meters of travel before the
        // next decision. Reserve the one-second loop for close threats instead
        // of running it for an entire approach.
        cadence = 5;
    else if (s.cur == Action::Fight)
        cadence = 10;
    else if (s.cur == Action::Barricade && p.threat <= .05f)
        // Sealing a door is steady work, not a panic loop.
        cadence = 30;
    else if (p.threat > .05f || s.cur == Action::Flee)
        // Panic decisions need to remain responsive, but movement is already
        // integrated over the interval. Ten seconds avoids burning most of
        // the day repeatedly re-scoring the same fleeing agent; close combat
        // and witness/threat events still interrupt sooner.
        cadence = 10;
    else if (s.hp < .8f)
        cadence = 60;
    // Scavenging represents travel and searching, not a per-second control
    // loop. Resolve it every five simulated minutes; threat wake-ups still
    // interrupt immediately through scheduleSurvivor().
    else if (s.cur == Action::Scavenge)
        cadence = 5 * SECONDS_PER_MINUTE;
    else if (s.cur == Action::Eat)
        // Eating is a need, not a ten-second control loop. If no food is
        // available an Eat action must not spin forever on failed attempts.
        cadence = routine;
    else if (s.cur == Action::HelpAlly || s.cur == Action::ShareFood)
        // Support and travel are continuous across the elapsed interval; a
        // minute-scale decision is enough, with immediate threat wakes.
        cadence = 5 * SECONDS_PER_MINUTE;
    else if (s.cur == Action::Commute || s.cur == Action::Explore)
        cadence = routine;
    else if (s.cur == Action::Rest || s.cur == Action::Hide)
        cadence = routine * 2;
    const std::uint64_t now = w.simSeconds;
    bool exactBoundary = false;
    if (s.infection != Survivor::InfectionState::None && s.infectionSecondsRemaining > 0) {
        std::uint64_t toInfectionEvent = s.infectionSecondsRemaining;
        if (s.infection == Survivor::InfectionState::Incubating &&
            s.infectionSecondsRemaining > s.infectionSymptomThresholdSeconds)
            toInfectionEvent = s.infectionSecondsRemaining - s.infectionSymptomThresholdSeconds;
        if (toInfectionEvent <= cadence) { cadence = toInfectionEvent; exactBoundary = true; }
    }
    if (s.cur == Action::Eat && now < s.lastMealSeconds + MIN_MEAL_INTERVAL_SECONDS) {
        const std::uint64_t untilMeal = s.lastMealSeconds + MIN_MEAL_INTERVAL_SECONDS - now;
        // Schedule the next useful meal attempt at its actual deadline. The
        // routine interval is only a maximum wait for background agents; it
        // should not force hourly no-effect Eat attempts during this cooldown.
        cadence = untilMeal;
        exactBoundary = true;
    }
    if (s.cur == Action::Drink && now < s.lastDrinkSeconds + MIN_DRINK_INTERVAL_SECONDS) {
        cadence = s.lastDrinkSeconds + MIN_DRINK_INTERVAL_SECONDS - now;
        exactBoundary = true;
    }
    const std::uint64_t shift = nextShiftBoundary(w, s);
    if (shift > now && shift != UINT64_MAX && shift - now <= cadence) {
        cadence = shift - now;
        exactBoundary = true;
    }
    // Align background updates into coarse time buckets. Urgent reactions and
    // known biological/work schedule deadlines retain their exact event times.
    if (!exactBoundary && cadence >= 30) {
        const std::uint64_t bucket = routine;
        const std::uint64_t due = now + cadence;
        cadence = ((due + bucket - 1) / bucket) * bucket - now;
    }
    return std::max<std::uint64_t>(1, cadence);
}

std::uint64_t zombieCadence(const Zombie& z, const ZPercept& p, std::uint64_t now) {
    if (p.preyIdx >= 0) {
        if (p.preyNeedsStairs || p.preyNeedsEntrance) return 10;
        if (p.inReach) {
            constexpr std::uint64_t attackCooldown = 8 * SIM_SECONDS_PER_TICK;
            if (z.cur == ZAction::Attack && z.lastAttackAttemptSeconds > 0) {
                const std::uint64_t attackReadyAt = z.lastAttackAttemptSeconds + attackCooldown;
                if (attackReadyAt > now) return attackReadyAt - now;
            }
            return 1;
        }
        const float distance = std::sqrt(dist2(z.pos, p.preyPos));
        if (distance < 6.f) return 3;
        if (distance < 15.f) return 8;
        return p.preyVisible >= .75f ? 20 : 30;
    }
    // Scent is a neighborhood-scale signal, not a reason to run every
    // zombie's full perception loop five times a minute. Movement is
    // integrated over this interval and loud events can still wake a zombie.
    if (p.noise > .05f) return 15;
    // Neighborhood scent supports purposeful movement, but does not require
    // second-scale steering across an entire county. Strong nearby activity
    // keeps a tighter cadence; distant trails use a two-minute update.
    if (p.scent > .65f) return 60;
    if (p.scent > .10f) return 180;
    if (p.scent > .01f) return 300;
    if (p.herdCount > 0) return 30 * SECONDS_PER_MINUTE;
    if (z.hasTarget && z.targetAge < 60.f) return 600;
    // Quiet zombies far from people, activity, and sound use a coarse LOD
    // update. Their movement is integrated in hourly wander segments, while
    // visible survivors and urgent sounds can interrupt this deadline.
    return 6 * SECONDS_PER_HOUR;
}

template<class Queue, class People>
void compactEventsIfNeeded(Queue& events, const People& people, ScheduleMetrics& metrics) {
    // Woken agents leave invalidated events in the priority queue until those
    // old deadlines reach its top. Bound that temporary growth to four slots
    // per agent; keep only the current generation when rebuilding.
    const std::size_t limit = std::max<std::size_t>(4096, people.size() * 4);
    if (events.size() <= limit) return;

    std::vector<AgentEvent> live;
    live.reserve(people.size());
    while (!events.empty()) {
        const AgentEvent event = events.top();
        events.pop();
        if (event.index < people.size()) {
            const auto& person = people[event.index];
            if (person.alive && person.scheduleGeneration == event.generation &&
                person.nextUpdateSeconds == event.due) {
                live.push_back(event);
                continue;
            }
        }
        ++metrics.staleEventsDiscarded;
    }
    Queue compacted(LaterAgentEvent{}, std::move(live));
    events.swap(compacted);
    ++metrics.queueCompactions;
}

void killSurvivor(World& w, std::uint32_t i) {
    Survivor& s = w.sv[i];
    if (!s.alive || s.hp > 0.f) return;
    s.alive = false;
    ++w.survivorDeaths[static_cast<int>(s.deathCause)];
    w.recordEvent(World::EventKind::SurvivorDied, s.entity, {}, s.pos,
                  static_cast<float>(static_cast<int>(s.deathCause)));
    w.survivorGrid.update(static_cast<int>(i), s.pos, false);
    w.scentGrid.update(static_cast<int>(i), s.pos, false);
    if (s.infection != Survivor::InfectionState::None) {
        w.turning.push_back({s.pos, s.t.fitness, 30, true, s.buildingSite, s.floor, s.entity});
    } else if (s.deathCause == Survivor::DeathCause::Zombie) {
        // Mauled to death before incubation finished: still rises, a bit
        // slower. Counted as an infection so the infection ledger balances.
        ++w.infections;
        ++w.postMortemTurns;
        w.turning.push_back({s.pos, s.t.fitness, 60, true, s.buildingSite, s.floor, s.entity});
    }
    for (int j : w.survivorGrid.query(s.pos, 25.f, 25.f)) {
        if (j < 0 || j >= static_cast<int>(w.sv.size()) || !w.sv[j].alive ||
            dist2(w.sv[j].pos, s.pos) > 625.f) continue;
        Survivor& witness = w.sv[j];
        const Bond* relationship = witness.findBond(s.entity);
        const float griefWeight = relationship
            ? clamp01(relationship->closeness * .55f + relationship->obligation * .25f +
                      relationship->familiarity * .20f)
            : 0.f;
        witness.n.morale = clamp01(witness.n.morale - .05f - .35f * griefWeight);
        if (relationship) {
            witness.adjustFear(s.entity, .12f * griefWeight);
            if (Bond* bond = witness.findBond(s.entity))
                if (bond->interactionCount < UINT32_MAX) ++bond->interactionCount;
        }
        witness.n.stress = clamp01(witness.n.stress + .15f);
        const float witnessAwareness = s.infection != Survivor::InfectionState::None ? .48f :
            (s.deathCause == Survivor::DeathCause::Zombie ? .36f : .10f);
        witness.outbreakAwareness = clamp01(witness.outbreakAwareness +
            witnessAwareness * (1.f - witness.outbreakAwareness));
        recordOutbreakEvidence(w, witness,
            crisisEvidenceBit(CrisisEvidence::DeathWitnessed), s.entity);
        w.scheduleSurvivor(static_cast<std::uint32_t>(j), w.simSeconds + 1, WakeReason::Witness);
    }
}
}

// Each zombie type rolls its own traits, so every zombie has a slightly different brain.
Zombie makeZombie(World& w, Vec pos, ZType type, float fit) {
    Zombie z; z.id = static_cast<std::uint32_t>(w.zb.size());
    z.entity = w.registerEntity(EntityKind::Zombie, w.zb.size());
    z.pos = pos; z.type = type; z.heading = w.rnd(0.f, 6.28f);
    switch (type) {
    case ZType::Walker: z.t = {w.rnd(0.52f, 0.76f), w.rnd(12.f, 20.f), w.rnd(0.7f, 1.2f), w.rnd(0.4f, 0.8f), w.rnd(0.2f, 0.7f), w.rnd(0.2f, 0.8f)}; z.hp = 1.f; break;
    case ZType::Runner: z.t = {w.rnd(1.00f, 1.30f), w.rnd(18.f, 26.f), w.rnd(1.0f, 1.5f), w.rnd(0.7f, 1.0f), w.rnd(0.4f, 0.9f), w.rnd(0.0f, 0.3f)}; z.hp = 1.f; break;
    case ZType::Brute:  z.t = {w.rnd(0.42f, 0.62f), w.rnd(10.f, 16.f), w.rnd(0.6f, 1.0f), w.rnd(0.8f, 1.0f), w.rnd(0.6f, 1.0f), w.rnd(0.3f, 0.9f)}; z.hp = 2.5f; break;
    default: break;
    }
    if (fit >= 0.f && type == ZType::Walker) z.t.speed = 0.52f + 0.30f * fit; // fit survivors turn into faster zombies
    return z;
}

World makeWorld(unsigned seed, int survivors, int zombies, int lootSpots) {
    World w; w.seed = seed; w.rng.seed(seed);
    for (int i = 0; i < lootSpots; i++) {
        Loot l; l.id = i; l.pos = {w.rnd(0, WORLD_WIDTH_M), w.rnd(0, WORLD_HEIGHT_M)};
        l.stock = 15; l.waterStock = 15;
        l.name = "Supply site " + std::to_string(i + 1); w.loot.push_back(std::move(l));
        w.loot.back().entity = w.registerEntity(EntityKind::Site, w.loot.size() - 1);
    }
    for (int i = 0; i < survivors; i++) {
        Survivor s; s.id = static_cast<std::uint32_t>(i); s.pos = {w.rnd(0, WORLD_WIDTH_M), w.rnd(0, WORLD_HEIGHT_M)};
        s.entity = w.registerEntity(EntityKind::Survivor, w.sv.size());
        s.t = {w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01(), w.rnd01()};
        s.heading = w.rnd(0.f, 6.28f);
        s.nutritionReserveDays = w.rnd(BODY_RESERVE_MIN_DAYS, BODY_RESERVE_MAX_DAYS);
        for (int k = 0; k < 2 && lootSpots > 0; k++) {
            int site = static_cast<int>(w.rnd(0.f, static_cast<float>(lootSpots) - .01f));
            if (std::find(s.knownLoot.begin(), s.knownLoot.end(), site) == s.knownLoot.end()) s.knownLoot.push_back(site);
        }
        s.initializeKnownLoot(w.loot.size());
        w.sv.push_back(s);
    }
    for (int i = 0; i < zombies; i++) {
        float r = w.rnd01();
        ZType type = r < 0.7f ? ZType::Walker : (r < 0.9f ? ZType::Runner : ZType::Brute);
        w.zb.push_back(makeZombie(w, {w.rnd(0, WORLD_WIDTH_M), w.rnd(0, WORLD_HEIGHT_M)}, type));
    }
    w.startingPopulation = static_cast<std::uint64_t>(survivors);
    w.survivorGrid.build(w.sv);
    w.scentGrid.build(w.sv, 500.f, 16.f);
    w.zombieGrid.build(w.zb);
    w.siteGrid.build(w.loot, 500.f);
    return w;
}

// Survivors who are near each other trade knowledge (rumors spread).
static std::size_t share(World& w, Survivor& a, Survivor& b) {
    // Gossip is deliberately incremental: one encounter should not copy a
    // county-wide map into both agents. Each direction examines a bounded
    // number of general, food, and water-location facts per contact.
    constexpr std::size_t maxNewSitesPerPerson = 2;
    std::size_t transferred = a.absorbLootKnowledge(b, maxNewSitesPerPerson);
    transferred += b.absorbLootKnowledge(a, maxNewSitesPerPerson);
    transferred += a.absorbWaterKnowledge(b, 1);
    transferred += b.absorbWaterKnowledge(a, 1);
    transferred += a.absorbFoodKnowledge(b, 1);
    transferred += b.absorbFoodKnowledge(a, 1);
    const auto passRumor = [&](Survivor& sender, Survivor& receiver) {
        const float gap = sender.outbreakAwareness - receiver.outbreakAwareness;
        if (gap <= .05f) return;
        float trust = .35f;
        float resentment = 0.f;
        if (const Bond* bond = sender.findBond(receiver.entity)) {
            trust = bond->trust;
            resentment = bond->resentment;
            if (bond->flags & (RelationshipFamily | RelationshipPartner |
                               RelationshipParent | RelationshipChild | RelationshipSibling))
                trust = std::max(trust, .85f);
        }
        const float messengerSkill = sender.skills[static_cast<int>(Skill::Negotiation)];
        const float transferRate = clamp01(.035f + .12f * trust +
            .035f * sender.t.sociability + .025f * messengerSkill +
            .02f * receiver.t.awareness) * (1.f - .30f * resentment);
        const float transfer = std::min(.14f, gap * transferRate);
        if (transfer < .005f) return;
        receiver.outbreakAwareness = clamp01(receiver.outbreakAwareness + transfer);
        recordOutbreakEvidence(w, receiver,
            crisisEvidenceBit(CrisisEvidence::RumorHeard), sender.entity);
        ++w.crisisRumorTransmissions;
    };
    passRumor(a, b);
    passRumor(b, a);
    const auto passFacts = [&](Survivor& sender, Survivor& receiver) {
        float trust = .15f, respect = .25f, familiarity = 0.f;
        float resentment = 0.f, fear = 0.f;
        if (const Bond* bond = sender.findBond(receiver.entity)) {
            trust = bond->trust;
            respect = bond->respect;
            familiarity = bond->familiarity;
            resentment = bond->resentment;
            fear = bond->fear;
            if (bond->flags & (RelationshipFamily | RelationshipPartner |
                               RelationshipParent | RelationshipChild | RelationshipSibling))
                trust = std::max(trust, .85f);
        }
        const float messengerSkill = sender.skills[static_cast<int>(Skill::Negotiation)];
        for (std::size_t factIndex = 0; factIndex < N_OUTBREAK_FACTS; ++factIndex) {
            const std::uint8_t bit = OUTBREAK_FACT_BITS[factIndex];
            if (receiver.outbreakKnowledge & bit) continue;
            const bool senderKnowsDirectly = (sender.outbreakKnowledge & bit) != 0;
            if (!senderKnowsDirectly && (sender.outbreakRumors & bit) == 0) continue;
            const float sourceConfidence = senderKnowsDirectly
                ? 1.f : clamp01(sender.outbreakFactConfidence[factIndex]);
            if (sourceConfidence <= 0.f) continue;
            const bool alreadyHeard = (receiver.outbreakRumors & bit) != 0;
            const EntityId lineageSource = senderKnowsDirectly
                ? sender.entity
                : (sender.outbreakRumorLineageSources[factIndex]
                    ? sender.outbreakRumorLineageSources[factIndex]
                    : sender.outbreakRumorSources[factIndex]);
            if (alreadyHeard && !lineageSource) continue;
            // Familiarity and respect make warnings more credible. Fear and
            // resentment suppress sharing, while family trust is protective.
            // Hearsay also loses weight at each hop, even when the messenger
            // is personally trusted.
            const float credibility = clamp01(.10f + .38f * trust + .12f * respect +
                .10f * familiarity + .12f * messengerSkill - .20f * resentment - .10f * fear);
            const float acceptanceChance = clamp01(credibility * (.45f + .55f * sourceConfidence));
            const std::uint64_t factStream = 0x4f5554425245414bULL + factIndex;
            const float roll = w.randomFor(sender.entity.value,
                receiver.entity.value ^ w.simSeconds, factStream);
            if (roll >= acceptanceChance) continue;
            const float receivedConfidence = clamp01(sourceConfidence * (.55f + .45f * credibility));
            if (alreadyHeard) {
                const float oldAwareness = receiver.outbreakAwareness;
                if (!recordOutbreakRumorCorroboration(w, receiver,
                        static_cast<OutbreakFact>(factIndex), sender.entity, lineageSource,
                        receivedConfidence, credibility)) continue;
                receiver.outbreakAwareness = clamp01(oldAwareness +
                    (.035f + .07f * credibility) * (1.f - oldAwareness));
            } else {
                if (!recordOutbreakRumor(w, receiver, static_cast<OutbreakFact>(factIndex),
                                         sender.entity, lineageSource, receivedConfidence))
                    continue;
                receiver.outbreakAwareness = clamp01(receiver.outbreakAwareness +
                    (.08f + .16f * credibility) * (.35f + .65f * receivedConfidence) *
                    (1.f - receiver.outbreakAwareness));
                recordOutbreakEvidence(w, receiver,
                    crisisEvidenceBit(CrisisEvidence::RumorHeard), sender.entity);
            }
        }
    };
    passFacts(a, b);
    passFacts(b, a);
    if (b.lastThreatAge + 5.f < a.lastThreatAge) { a.lastThreatPos = b.lastThreatPos; a.lastThreatAge = b.lastThreatAge + 5.f; }
    else if (a.lastThreatAge + 5.f < b.lastThreatAge) { b.lastThreatPos = a.lastThreatPos; b.lastThreatAge = a.lastThreatAge + 5.f; }
    return transferred;
}

void step(World& w, std::uint64_t stopAt) {
    std::uint64_t now = w.simSeconds;
    if (!w.noiseGridInitialized) {
        w.noiseGrid.build(w.noises, 64.f);
        w.noiseGridInitialized = true;
        ++w.noiseGridBuilds;
    }
    w.expireNoises(now);
    if (!w.schedulerInitialized) {
        // Stagger startup work over five minutes so initialization does not
        // force the entire county population through AI on the same second.
        for (std::uint32_t i = 0; i < w.sv.size(); ++i) {
            w.sv[i].lastUpdateSeconds = now;
            if (w.sv[i].infection != Survivor::InfectionState::None)
                w.sv[i].infectionLastUpdateSeconds = now;
            const std::uint64_t offset = static_cast<int>(i) == w.patientZero ? 0 :
                static_cast<std::uint64_t>(w.randomFor(i, 0, 901) * 300.f);
            w.scheduleSurvivor(i, now + offset);
        }
        for (std::uint32_t i = 0; i < w.zb.size(); ++i) {
            w.zb[i].lastUpdateSeconds = now;
            const std::uint64_t offset = static_cast<std::uint64_t>(w.randomFor(i, 0, 902) * 30.f);
            w.scheduleZombie(i, now + offset);
        }
        w.schedulerInitialized = true;
    }

    if (stopAt <= now) return;
    std::uint64_t nextTime = std::min(stopAt,
        std::min(nextValidEvent(w.survivorEvents, w.sv, w.survivorScheduleMetrics),
                 nextValidEvent(w.zombieEvents, w.zb, w.zombieScheduleMetrics)));
    for (const Turning& t : w.turning)
        if (t.timer >= 0) nextTime = std::min(nextTime, now + static_cast<std::uint64_t>(t.timer));
    if (w.nextNoisePruneSeconds > now)
        nextTime = std::min(nextTime, w.nextNoisePruneSeconds);
    if (w.outbreakPending && w.outbreakStartSeconds > now)
        nextTime = std::min(nextTime, w.outbreakStartSeconds);
    if (w.supply.enabled && w.supply.nextTickSeconds > now)
        nextTime = std::min(nextTime, w.supply.nextTickSeconds);
    const std::uint64_t nextMidnight = (now / SECONDS_PER_DAY + 1) * SECONDS_PER_DAY;
    nextTime = std::min(nextTime, nextMidnight);
    if (nextTime == UINT64_MAX) return;
    const std::uint64_t elapsedWorldSeconds = nextTime - now;
    now = nextTime;
    w.simSeconds = now;
    const auto maintenanceStart = std::chrono::steady_clock::now();
    if (w.outbreakPending && now >= w.outbreakStartSeconds) seedDelayedOutbreak(w);
    if (w.supply.enabled) tickSupplyChain(w, now);

    // Recharge natural springs/community wells once at the county's daily
    // boundary. The finite local buffer caps stored water; only actual liters
    // entering a site are counted as newly produced for the resource ledger.
    if (now > 0 && now % SECONDS_PER_DAY == 0) {
        for (Loot& site : w.loot) {
            if (site.dailyWaterReplenishment <= 0 || site.waterStock >= site.waterCapacity)
                continue;
            const int recharged = std::min(site.dailyWaterReplenishment,
                                          site.waterCapacity - site.waterStock);
            site.waterStock += recharged;
            w.waterProduced += static_cast<std::uint64_t>(recharged);
        }
    }

    // Advance world-level timers directly to the next scheduled event.
    w.expireNoises(now);

    // Dead survivors rise after an incubation delay. Time jumps land exactly
    // on a turning deadline, so no per-second timer scan is needed.
    for (auto& t : w.turning)
        t.timer -= static_cast<int>(std::min<std::uint64_t>(elapsedWorldSeconds, INT32_MAX));
    for (size_t k = 0; k < w.turning.size();) {
        if (w.turning[k].timer <= 0) {
            if (w.turning[k].infected) {
                const std::uint32_t id = static_cast<std::uint32_t>(w.zb.size());
                // Most newly risen are walkers, with occasional runners and
                // durable brutes so a lone survivor can sometimes escape but
                // a growing outbreak can close distance and overwhelm groups.
                const float typeRoll = w.rnd01();
                const ZType risenType = typeRoll < 0.70f ? ZType::Walker
                    : (typeRoll < 0.90f ? ZType::Runner : ZType::Brute);
                w.zb.push_back(makeZombie(w, w.turning[k].pos, risenType, w.turning[k].fitness));
                w.zb.back().buildingSite = w.turning[k].buildingSite;
                w.zb.back().floor = w.turning[k].floor;
                w.zb.back().lastUpdateSeconds = now;
                w.zombieGrid.update(static_cast<int>(id), w.zb.back().pos, true);
                w.scheduleZombie(id, now + 1, WakeReason::Reanimation);
                ++w.reanimations;
                w.recordEvent(World::EventKind::ZombieReanimated, w.zb.back().entity, {},
                              w.zb.back().pos, static_cast<float>(static_cast<int>(risenType)));
                w.survivorGrid.forEach(w.zb.back().pos, 40.f, 8.f, [&](int observerIndex) {
                    if (observerIndex < 0 || observerIndex >= static_cast<int>(w.sv.size())) return;
                    Survivor& observer = w.sv[observerIndex];
                    if (!observer.alive) return;
                    const bool sameSpace =
                        (observer.buildingSite < 0 && w.zb.back().buildingSite < 0) ||
                        (observer.buildingSite >= 0 &&
                         observer.buildingSite == w.zb.back().buildingSite &&
                         observer.floor == w.zb.back().floor);
                    if (!sameSpace || dist2(observer.pos, w.zb.back().pos) >
                        observer.sight() * observer.sight()) return;
                    observer.outbreakAwareness = clamp01(observer.outbreakAwareness +
                        .55f * (1.f - observer.outbreakAwareness));
                    recordOutbreakEvidence(w, observer,
                        crisisEvidenceBit(CrisisEvidence::ReanimationSeen), w.zb.back().entity);
                    recordOutbreakFact(w, observer, OutbreakFact::ZombieThreat, w.zb.back().entity);
                    recordOutbreakFact(w, observer, OutbreakFact::Reanimation, w.zb.back().entity);
                    const EntityId deceased = w.turning[k].deceased;
                    if (observer.witnessedBiteOf(deceased, now, 24 * SECONDS_PER_HOUR)) {
                        const float medical = observer.skills[static_cast<int>(Skill::Medical)];
                        const float awarenessSkill = observer.skills[static_cast<int>(Skill::Awareness)];
                        const float inferenceChance = clamp01(.55f + .25f * medical +
                                                               .20f * awarenessSkill);
                        const float inferenceRoll = w.randomFor(observer.entity.value,
                            deceased.value, 0x5245414e494d4249ULL);
                        if (inferenceRoll < inferenceChance)
                            recordOutbreakFact(w, observer, OutbreakFact::BiteTransmission,
                                               deceased);
                    }
                    w.scheduleSurvivor(static_cast<std::uint32_t>(observerIndex), now + 1,
                                       WakeReason::Witness);
                });
            }
            w.turning.erase(w.turning.begin() + k);
        } else k++;
    }
    w.phaseTimings.worldMaintenanceNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - maintenanceStart).count());

    struct SurvivorDecision { std::uint32_t id; float dt; Percept percept; Action nextAction; };
    const auto survivorDue = dueAgents(w.survivorEvents, w.sv, now, w.survivorScheduleMetrics);
    w.survivorThinkEvents += survivorDue.size();
    for (std::uint32_t i : survivorDue)
        if (i < w.sv.size()) ++w.survivorUpdatesByAction[static_cast<std::size_t>(w.sv[i].cur)];
    std::vector<SurvivorDecision> decisions(survivorDue.size());
    std::vector<float> elapsed(survivorDue.size(), 1.f);
    std::vector<std::uint8_t> becameSymptomatic(survivorDue.size(), 0);
    auto phaseStart = std::chrono::steady_clock::now();
    // Advance private timers and needs first. This is its own parallel phase:
    // the following perception phase reads neighboring agents' health/state,
    // so no thread may still be writing those fields while others sense them.
#ifdef _OPENMP
#pragma omp parallel for schedule(static) if(survivorDue.size() >= 64)
#endif
    for (int k = 0; k < static_cast<int>(survivorDue.size()); ++k) {
        const std::uint32_t i = survivorDue[k];
        Survivor& s = w.sv[i];
        const float dt = static_cast<float>(now - s.lastUpdateSeconds);
        elapsed[k] = dt;
        s.lastUpdateSeconds = now;
        if (!s.alive) continue;
        s.lastThreatAge += dt;
        if (s.infection != Survivor::InfectionState::None) {
            const bool wasIncubating = s.infection == Survivor::InfectionState::Incubating;
            const std::uint64_t infectionDt = now >= s.infectionLastUpdateSeconds
                ? now - s.infectionLastUpdateSeconds : 0;
            s.infectionLastUpdateSeconds = now;
            s.infectionSecondsRemaining = s.infectionSecondsRemaining > infectionDt
                ? s.infectionSecondsRemaining - infectionDt : 0;
            if (s.infectionSecondsRemaining <= s.infectionSymptomThresholdSeconds)
                s.infection = Survivor::InfectionState::Symptomatic;
            if (wasIncubating && s.infection == Survivor::InfectionState::Symptomatic) {
                becameSymptomatic[static_cast<std::size_t>(k)] = 1;
                s.outbreakAwareness = std::max(s.outbreakAwareness, .42f);
            }
            if (s.infection == Survivor::InfectionState::Symptomatic) {
                if (s.infectionSecondsRemaining == 0) {
                    s.deathCause = Survivor::DeathCause::Infection;
                    s.hp = 0.f;
                }
            }
        }
        // Infection expiry is a terminal death event. Do not let the normal
        // resting-health recovery later in this update revive the patient
        // before the passive-death pass can queue reanimation.
        if (s.hp <= 0.f) continue;
        s.n.hunger = clamp01(s.n.hunger + dt / static_cast<float>(HUNGER_FULL_SECONDS));
        const float hydrationExertion = (s.cur == Action::Flee || s.cur == Action::Fight) ? 1.6f :
            (s.cur == Action::Work || s.cur == Action::Scavenge || s.cur == Action::Explore) ? 1.25f : 1.f;
        s.n.thirst = clamp01(s.n.thirst + hydrationExertion * dt /
                             static_cast<float>(THIRST_FULL_SECONDS));
        float fatigueLoad = 1.f;
        switch (s.cur) {
        case Action::Rest: fatigueLoad = 0.f; break;
        case Action::Hide: fatigueLoad = 0.20f; break;
        case Action::Barricade: fatigueLoad = 1.8f; break;
        case Action::Eat: fatigueLoad = 0.35f; break;
        case Action::Flee:
        case Action::Fight: fatigueLoad = 2.5f; break;
        case Action::Scavenge:
        case Action::Explore: fatigueLoad = 1.5f; break;
        case Action::Commute:
        case Action::JoinGroup:
        case Action::HelpAlly: fatigueLoad = 1.2f; break;
        case Action::Work: fatigueLoad = 1.15f; break;
        default: break;
        }
        s.n.fatigue = clamp01(s.n.fatigue + fatigueLoad * dt /
                              static_cast<float>(FATIGUE_AWAKE_SECONDS_TO_FULL));
        const float exertion = (s.cur == Action::Flee || s.cur == Action::Fight) ? 1.5f :
                               (s.cur == Action::Scavenge || s.cur == Action::Explore || s.cur == Action::Work) ? 1.2f : 1.f;
        const float reserveBefore = s.nutritionReserveDays;
        const float reserveUse = exertion * dt / static_cast<float>(SECONDS_PER_DAY);
        s.nutritionReserveDays = std::max(0.f, reserveBefore - reserveUse);
        const float waterReserveBefore = s.hydrationReserveDays;
        const float waterReserveUse = hydrationExertion * dt / static_cast<float>(SECONDS_PER_DAY);
        s.hydrationReserveDays = std::max(0.f, waterReserveBefore - waterReserveUse);
        float starvationDamage = 0.f;
        float dehydrationDamage = 0.f;
        if (reserveBefore <= reserveUse) {
            const float starvingSeconds = reserveBefore * SECONDS_PER_DAY / exertion;
            starvationDamage = std::max(0.f, dt - starvingSeconds) /
                               (STARVATION_FATAL_DAYS * static_cast<float>(SECONDS_PER_DAY));
        } else if (s.cur == Action::Rest) {
            const float recovery = dt / (14.f * static_cast<float>(SECONDS_PER_DAY));
            s.hp = std::min(1.f, s.hp + recovery);
        }
        if (waterReserveBefore <= waterReserveUse) {
            const float dehydratedSeconds = waterReserveBefore * SECONDS_PER_DAY / hydrationExertion;
            dehydrationDamage = std::max(0.f, dt - dehydratedSeconds) /
                                (DEHYDRATION_FATAL_DAYS * static_cast<float>(SECONDS_PER_DAY));
        }
        s.hp -= starvationDamage + dehydrationDamage;
        if (s.hp <= 0.f) {
            s.hp = 0.f;
            if (starvationDamage > 0.f || dehydrationDamage > 0.f) {
                s.deathCause = starvationDamage >= dehydrationDamage
                    ? Survivor::DeathCause::Starvation : Survivor::DeathCause::Dehydration;
            }
        }
    }

    // Event history is written in stable order after the parallel state phase.
    for (std::size_t k = 0; k < survivorDue.size(); ++k) {
        if (!becameSymptomatic[k]) continue;
        Survivor& s = w.sv[survivorDue[k]];
        recordOutbreakEvidence(w, s,
            crisisEvidenceBit(CrisisEvidence::SymptomsExperienced), s.entity);
        w.recordEvent(World::EventKind::SymptomsStarted, s.entity, {}, s.pos, s.biteSeverity);
        if (s.alive && s.hp > 0.f && s.lastBiteSeconds > 0) {
            const float medical = s.skills[static_cast<int>(Skill::Medical)];
            const float awarenessSkill = s.skills[static_cast<int>(Skill::Awareness)];
            const float inferenceChance = clamp01(.50f + .25f * medical + .25f * awarenessSkill);
            const float inferenceRoll = w.randomFor(s.entity.value, s.lastBiteSeconds,
                                                     0x53594d5054424954ULL);
            if (inferenceRoll < inferenceChance)
                recordOutbreakFact(w, s, OutbreakFact::BiteTransmission,
                                   s.lastBiteSource ? s.lastBiteSource : s.entity);
        }
    }

    // Finish passive deaths and remove them from the spatial index before
    // perception begins, so every worker sees one stable population snapshot.
    for (std::uint32_t i : survivorDue) killSurvivor(w, i);
    w.phaseTimings.survivorStateNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - phaseStart).count());

    phaseStart = std::chrono::steady_clock::now();
#ifdef _OPENMP
#pragma omp parallel for schedule(static) if(survivorDue.size() >= 64)
#endif
    for (int k = 0; k < static_cast<int>(survivorDue.size()); ++k) {
        const std::uint32_t i = survivorDue[k];
        Survivor& s = w.sv[i];
        if (!s.alive) {
            decisions[k] = {i, elapsed[k], Percept{}, s.cur};
            continue;
        }
        const float dt = elapsed[k];
        Percept p = perceive(w, static_cast<int>(i));
        const float stressDecay = std::pow(.97f, dt);
        const float stressRate = .05f * p.threat +
            (s.infection == Survivor::InfectionState::Symptomatic ? .00008f * s.biteSeverity : 0.f);
        s.n.stress = clamp01(s.n.stress * stressDecay +
            stressRate * (1.f - stressDecay) / .03f);
        s.n.morale = clamp01(s.n.morale + (p.groupSize > 0 ? .0015f : -.0008f) * dt - p.threat * .002f * dt);
        const auto scores = scoreActions(w, s, p);
        const Action nextAction = static_cast<Action>(std::max_element(scores.begin(), scores.end()) - scores.begin());
        decisions[k] = {i, dt, p, nextAction};
    }
    w.phaseTimings.survivorDecisionNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - phaseStart).count());

    // Perception runs in parallel, but knowledge and journal updates commit in
    // stable survivor order before social sharing can transmit a rumor.
    for (const SurvivorDecision& d : decisions) {
        Survivor& s = w.sv[d.id];
        if (s.alive) {
            for (std::size_t fact = 0; fact < N_OUTBREAK_FACTS; ++fact)
                if (d.percept.outbreakKnowledgeLearned & OUTBREAK_FACT_BITS[fact])
                    recordOutbreakFact(w, s, static_cast<OutbreakFact>(fact),
                                       d.percept.outbreakKnowledgeSources[fact]);
            recordOutbreakEvidence(w, s, d.percept.outbreakEvidence,
                                   d.percept.outbreakEvidenceSource);
        }
    }

    // Resolve actions and shared-resource effects in stable entity order.
    phaseStart = std::chrono::steady_clock::now();
    for (const SurvivorDecision& d : decisions) {
        Survivor& s = w.sv[d.id];
        if (s.alive && s.hp > 0.f) {
            Action nextAction = d.nextAction;
            // Resolve the action chosen at the previous decision point across
            // its elapsed interval using the perception snapshot from then.
            const Percept actionPercept = s.hasActionPercept ? s.actionPercept : Percept{};
            if (d.dt > 0.f) {
                const Action action = s.cur;
                const float foodDistanceBefore = action == Action::Scavenge && actionPercept.foodIdx >= 0 &&
                    actionPercept.foodIdx < static_cast<int>(w.loot.size())
                    ? dist2(s.pos, w.loot[actionPercept.foodIdx].pos) : -1.f;
                ActionOutcome outcome;
                if (action == Action::Fight && d.percept.zIdx < 0) {
                    // Cancel a stale melee approach as soon as the fresh
                    // perception loses the target; do not spend its new,
                    // coarser pursuit interval walking at an unseen location.
                    const int staleTarget = actionPercept.zIdx;
                    if (staleTarget >= 0 && staleTarget < static_cast<int>(w.zb.size()) &&
                        !w.zb[staleTarget].alive)
                        ++w.combat.survivorFightDeadTarget;
                    else
                        ++w.combat.survivorFightNoTarget;
                    outcome = ActionOutcome::NoTarget;
                } else {
                    outcome = act(w, static_cast<int>(d.id), actionPercept, d.dt);
                }
                recordOutcome(w.survivorActionOutcomes, static_cast<std::size_t>(action), outcome);
                // Eating and drinking change the need that selected the
                // current action immediately. Re-score this one agent after a
                // successful instant action so a stale pre-meal/pre-drink
                // decision does not occupy another full background interval.
                if (outcome == ActionOutcome::Progress &&
                    (action == Action::Eat || action == Action::Drink)) {
                    const auto refreshedScores = scoreActions(w, s, d.percept);
                    nextAction = static_cast<Action>(std::max_element(
                        refreshedScores.begin(), refreshedScores.end()) - refreshedScores.begin());
                }
                if (action == Action::Scavenge && s.foodTargetSite >= 0 &&
                    actionPercept.foodIdx == s.foodTargetSite && actionPercept.foodIdx >= 0 &&
                    actionPercept.foodIdx < static_cast<int>(w.loot.size())) {
                    const float foodDistanceAfter = dist2(s.pos, w.loot[actionPercept.foodIdx].pos);
                    if (outcome == ActionOutcome::Progress &&
                        (foodDistanceBefore < 0.f || foodDistanceAfter + 4.f < foodDistanceBefore ||
                         foodDistanceAfter < 4.f)) {
                        s.foodPlanLastProgressSeconds = now;
                    } else if (s.foodPlanLastProgressSeconds && now >= s.foodPlanLastProgressSeconds + 2 * SECONDS_PER_HOUR) {
                        s.foodFailedSite = actionPercept.foodIdx;
                        s.foodRetryAfterSeconds = now + 6 * SECONDS_PER_HOUR;
                        ++w.foodRestockPlansFailed;
                        s.foodTargetSite = -1;
                        s.foodPlanStartedSeconds = 0;
                        s.foodPlanLastProgressSeconds = 0;
                    }
                }
            }
            w.actionTicks[static_cast<int>(s.cur)] += static_cast<long>(d.dt);
            int j = actionPercept.friendIdx;
            if (j < 0 || j >= static_cast<int>(w.sv.size()) || !w.sv[j].alive ||
                dist2(s.pos, w.sv[j].pos) >= 64.f)
                j = actionPercept.allyIdx;
            if (j >= 0 && j < static_cast<int>(w.sv.size()) && w.sv[j].alive &&
                dist2(s.pos, w.sv[j].pos) < 64.f) {
                const bool formedBySelf = s.recordContact(w.sv[j].entity, d.dt, now);
                const bool formedByAlly = w.sv[j].recordContact(s.entity, d.dt, now);
                if (formedBySelf || formedByAlly) {
                    ++w.contactRelationshipsFormed;
                    w.recordEvent(World::EventKind::RelationshipFormed,
                                  s.entity, w.sv[j].entity, s.pos,
                                  static_cast<float>(RelationshipAcquaintance));
                }
            constexpr std::uint64_t knowledgeShareInterval = 10 * SECONDS_PER_MINUTE;
            Survivor& ally = w.sv[j];
            const bool selfCanShare = s.lastKnowledgeShareSeconds == 0 ||
                now >= s.lastKnowledgeShareSeconds + knowledgeShareInterval;
            const bool allyCanShare = ally.lastKnowledgeShareSeconds == 0 ||
                now >= ally.lastKnowledgeShareSeconds + knowledgeShareInterval;
            if (selfCanShare && allyCanShare) {
                ++w.knowledgeShareCalls;
                w.knowledgeItemsTransferred += share(w, s, ally);
                const std::uint64_t shareTime = now == 0 ? 1 : now;
                s.lastKnowledgeShareSeconds = shareTime;
                ally.lastKnowledgeShareSeconds = shareTime;
            }
            }
            if (d.percept.zIdx >= 0) {
                const int bucket = nextAction == Action::Fight ? 0 : nextAction == Action::Flee ? 1 :
                                   nextAction == Action::Hide ? 2 : 3;
                ++w.combat.viewDecisions[s.weapon != WeaponKind::None ? 1 : 0][bucket];
            }
            s.cur = nextAction;
            s.actionPercept = d.percept;
            s.hasActionPercept = true;
            const bool currentlyOnShift =
                (s.lifeStatus == LifeStatus::Employed || s.lifeStatus == LifeStatus::Student) &&
                s.workSite >= 0 &&
                (s.nightShift ? (w.hourOfDay() >= s.shiftStartHour || w.hourOfDay() < s.shiftEndHour)
                              : (w.hourOfDay() >= s.shiftStartHour && w.hourOfDay() < s.shiftEndHour));
            const float evacuationDrive = evacuationDriveFor(s, d.percept.outbreakAwareness);
            const bool awayFromHome = s.homeSite >= 0 &&
                s.homeSite < static_cast<int>(w.loot.size()) &&
                dist2(s.pos, w.loot[s.homeSite].pos) > 100.f;
            if (!s.crisisEvacuating && !s.shelteringFromWork(now) && currentlyOnShift && awayFromHome &&
                d.percept.outbreakAwareness >= .48f && evacuationDrive >= .68f) {
                s.crisisEvacuating = true;
                s.crisisEvacuationStartSeconds = now;
                const EntityId home = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size())
                    ? w.loot[s.homeSite].entity : EntityId{};
                ++w.crisisEvacuationsStarted;
                w.recordEvent(World::EventKind::CrisisEvacuationStarted,
                              s.entity, home, s.pos, evacuationDrive);
            }
            const int evacuationDestination = evacuationSiteFor(w, s);
            if (s.crisisEvacuating && evacuationDestination >= 0 &&
                evacuationDestination < static_cast<int>(w.loot.size()) && d.percept.threat < .20f &&
                dist2(s.pos, w.loot[evacuationDestination].pos) <= 100.f) {
                // Evacuation is a journey to temporary safety, not a permanent
                // job lockout. Once home and locally safe, the person may
                // reassess later shifts using their traits, awareness, and needs.
                s.crisisEvacuating = false;
                s.crisisShelterUntilSeconds = now + 24 * SECONDS_PER_HOUR;
                ++w.crisisEvacuationsCompleted;
                w.recordEvent(World::EventKind::CrisisEvacuationCompleted,
                              s.entity, w.loot[evacuationDestination].entity, s.pos,
                              s.outbreakAwareness);
                // Arriving is the start of waiting it out, not the end of the story.
                beginSheltering(w, s, evacuationDestination);
                s.evacuationSite = -1;
            }
            if (s.crisisEvacuating && now >= s.crisisEvacuationStartSeconds + 6 * SECONDS_PER_HOUR) {
                // Never lock someone out of their job forever if they were
                // diverted or home is unreachable; they may re-trigger later.
                s.crisisEvacuating = false;
                s.crisisShelterUntilSeconds = now + 24 * SECONDS_PER_HOUR;
                ++w.crisisEvacuationsAbandoned;
            }
            updateCrisisState(w, s);
            if (s.cur == Action::Scavenge && needsFoodRestock(w, s) &&
                d.percept.foodIdx >= 0 && d.percept.foodIdx != s.homeSite) {
                if (s.foodTargetSite != d.percept.foodIdx) {
                    s.foodPlanStartedSeconds = now;
                    s.foodPlanLastProgressSeconds = now;
                    ++w.foodRestockPlansStarted;
                }
                s.foodTargetSite = d.percept.foodIdx;
            } else {
                s.foodTargetSite = -1;
                s.foodPlanStartedSeconds = 0;
                s.foodPlanLastProgressSeconds = 0;
            }
            const bool householdWaterAccessible = s.homeSite >= 0 &&
                s.homeSite < static_cast<int>(w.loot.size()) &&
                w.loot[s.homeSite].waterStock > 0 &&
                dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f;
            const bool buildingWaterAvailable = s.buildingSite >= 0 &&
                s.buildingSite < static_cast<int>(w.loot.size()) &&
                w.loot[s.buildingSite].waterStock > 0;
            const bool waterTripUrgent = s.water < 6 &&
                (s.hydrationReserveDays < WATER_RESERVE_MIN_DAYS + 1.f || s.n.thirst > .65f);
            if (s.cur == Action::Scavenge && waterTripUrgent &&
                !householdWaterAccessible && !buildingWaterAvailable &&
                d.percept.waterIdx >= 0 && d.percept.waterIdx < static_cast<int>(w.loot.size()) &&
                d.percept.waterIdx != s.homeSite && w.loot[d.percept.waterIdx].waterStock > 0) {
                s.waterTargetSite = d.percept.waterIdx;
            } else if (s.cur != Action::Scavenge || !waterTripUrgent ||
                       householdWaterAccessible || buildingWaterAvailable || s.water >= 6 ||
                       s.waterTargetSite < 0 || s.waterTargetSite >= static_cast<int>(w.loot.size()) ||
                       w.loot[s.waterTargetSite].waterStock <= 0) {
                s.waterTargetSite = -1;
            }
            if (s.cur == Action::Scavenge && farmNeedsInputRestock(w, s) &&
                d.percept.lootIdx >= 0 && d.percept.lootIdx < static_cast<int>(w.loot.size()) &&
                farmSupplierForWorker(w, s, w.loot[d.percept.lootIdx])) {
                s.farmInputTargetSite = d.percept.lootIdx;
            } else if (s.cur != Action::Scavenge || !farmNeedsInputRestock(w, s) ||
                       s.farmInputTargetSite < 0 ||
                       s.farmInputTargetSite >= static_cast<int>(w.loot.size()) ||
                       !farmSupplierForWorker(w, s, w.loot[s.farmInputTargetSite])) {
                s.farmInputTargetSite = -1;
            }
            if (s.hp <= 0.f && s.deathCause == Survivor::DeathCause::Other)
                s.deathCause = Survivor::DeathCause::Zombie;
            killSurvivor(w, d.id);
            w.survivorGrid.update(static_cast<int>(d.id), s.pos, s.alive);
            w.scentGrid.update(static_cast<int>(d.id), s.pos, s.alive);
            if (d.percept.zIdx >= 0 && d.percept.zIdx < static_cast<int>(w.zb.size())) {
                Zombie& visibleZombie = w.zb[d.percept.zIdx];
                constexpr std::uint64_t visibleWakeCooldown = SECONDS_PER_MINUTE;
                const bool cooldownElapsed = visibleZombie.lastThreatWakeSeconds == 0 ||
                    now >= visibleZombie.lastThreatWakeSeconds + visibleWakeCooldown;
                const bool notAlreadySoon = visibleZombie.nextUpdateSeconds == 0 ||
                    visibleZombie.nextUpdateSeconds > now + 10 * SECONDS_PER_MINUTE;
                if (visibleZombie.alive && cooldownElapsed && notAlreadySoon) {
                    visibleZombie.lastThreatWakeSeconds = now == 0 ? 1 : now;
                    w.scheduleZombie(static_cast<std::uint32_t>(d.percept.zIdx), now + 1,
                                     WakeReason::Threat);
                }
            }
            if (s.alive) {
                w.scheduleSurvivor(d.id, now + survivorCadence(w, s, d.percept));
            }
        } else {
            killSurvivor(w, d.id);
        }
    }
    w.phaseTimings.survivorResolveNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - phaseStart).count());
    // A sound is an event: nearby zombies should not wait for their routine
    // long-interval update before they begin investigating it.
    for (const std::uint32_t noiseIndex : w.pendingZombieWakeNoiseIndices) {
        if (noiseIndex >= w.noises.size()) continue;
        Noise& noise = w.noises[noiseIndex];
        if (!noise.alive || noise.zombie || !noise.urgent || noise.wokeZombies) continue;
        noise.wokeZombies = true;
        const float wakeRadius = std::max(8.f, noise.loud * 45.f);
        for (int zi : w.zombieGrid.query(noise.pos, wakeRadius, wakeRadius))
            if (zi >= 0 && zi < static_cast<int>(w.zb.size()) && w.zb[zi].alive &&
                dist2(noise.pos, w.zb[zi].pos) < wakeRadius * wakeRadius &&
                (w.zb[zi].lastSoundWakeSeconds == 0 || now >= w.zb[zi].lastSoundWakeSeconds + 5)) {
                w.zb[zi].lastSoundWakeSeconds = now == 0 ? 1 : now;
                w.scheduleZombie(static_cast<std::uint32_t>(zi), now + 1, WakeReason::Sound);
            }
    }
    w.pendingZombieWakeNoiseIndices.clear();

    // ---- Zombies: only due agents sense/think/move this world-second. ----
    auto zombieDue = dueAgents(w.zombieEvents, w.zb, now, w.zombieScheduleMetrics);
    // A zombie may resolve at most once per simulation second. The scheduler
    // generations normally guarantee unique due IDs; retain a hard guard and
    // expose any violation instead of double-processing one zombie in parallel.
    const std::size_t zombieDueCount = zombieDue.size();
    const auto uniqueZombieDueEnd = std::unique(zombieDue.begin(), zombieDue.end());
    w.combat.duplicateZombieDueEvents += static_cast<std::uint64_t>(
        zombieDueCount - static_cast<std::size_t>(uniqueZombieDueEnd - zombieDue.begin()));
    zombieDue.erase(uniqueZombieDueEnd, zombieDue.end());
    w.zombieThinkEvents += zombieDue.size();
    for (std::uint32_t i : zombieDue)
        if (i < w.zb.size()) ++w.zombieUpdatesByAction[static_cast<std::size_t>(w.zb[i].cur)];
    struct ZombieDecision { std::uint32_t id; float dt; ZPercept percept; ZAction nextAction; };
    std::vector<ZombieDecision> zombieDecisions(zombieDue.size());
    phaseStart = std::chrono::steady_clock::now();
#ifdef _OPENMP
#pragma omp parallel for schedule(static) if(zombieDue.size() >= 32)
#endif
    for (int k = 0; k < static_cast<int>(zombieDue.size()); ++k) {
        const std::uint32_t zi = zombieDue[k];
        Zombie& z = w.zb[zi];
        const float dt = static_cast<float>(now - z.lastUpdateSeconds);
        z.lastUpdateSeconds = now;
        z.targetAge += dt;
        ZPercept p = zperceive(w, static_cast<int>(zi));
        const auto scores = scoreZombie(w, z, p);
        const ZAction nextAction = static_cast<ZAction>(std::max_element(scores.begin(), scores.end()) - scores.begin());
        zombieDecisions[k] = {zi, dt, p, nextAction};
    }
    w.phaseTimings.zombieDecisionNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - phaseStart).count());
    // Resolve movement, bites, grid changes and survivor wakeups in stable ID
    // order. Perception above reads one immutable snapshot, so several zombies
    // may choose the same survivor. Every bite then validates the live state;
    // a lethal hit removes that survivor before the next zombie resolves.
    phaseStart = std::chrono::steady_clock::now();
    w.biteActorsThisStep.clear();
    const std::uint64_t bitesBeforeZombieResolve = w.bites;
    for (const ZombieDecision& decision : zombieDecisions) {
        const std::uint32_t zi = decision.id;
        const float dt = decision.dt;
        const ZPercept& p = decision.percept;
        Zombie& z = w.zb[zi];
        const ZAction actionDuringInterval = z.cur;
        ZPercept actionPercept = z.hasActionPercept ? z.actionPercept : ZPercept{};
        const bool attackTargetAlreadyDead = actionDuringInterval == ZAction::Attack &&
            actionPercept.preyIdx >= 0 && actionPercept.preyIdx < static_cast<int>(w.sv.size()) &&
            !w.sv[actionPercept.preyIdx].alive;
        // If another zombie killed the old victim and a living person is
        // already within bite reach, redirect this attack resolution to that
        // current target. zact still enforces the attack recovery timer.
        if (dt > 0.f && attackTargetAlreadyDead && p.inReach &&
            p.preyIdx >= 0 && p.preyIdx < static_cast<int>(w.sv.size()) &&
            w.sv[p.preyIdx].alive) {
            actionPercept = p;
            ++w.combat.zombieAttackRetargets;
        }
        if (dt > 0.f) {
            const ZAction action = z.cur;
            const std::uint64_t bitesBeforeAction = w.bites;
            const ActionOutcome outcome = zact(w, static_cast<int>(zi), actionPercept, dt);
            if (w.bites > bitesBeforeAction && actionPercept.preyIdx >= 0 &&
                actionPercept.preyIdx < static_cast<int>(w.sv.size()))
                w.biteActorsThisStep.emplace_back(static_cast<std::uint32_t>(actionPercept.preyIdx), zi);
            recordOutcome(w.zombieActionOutcomes, static_cast<std::size_t>(action), outcome);
        }
        w.zActionTicks[static_cast<int>(z.cur)] += static_cast<long>(dt);
        const float frenzyDecay = std::pow(.99f, dt);
        const float frenzyRate = (actionPercept.preyVisible > .1f || actionPercept.noise > .1f) ? .03f : 0.f;
        z.frenzy = clamp01(z.frenzy * frenzyDecay + frenzyRate * (1.f - frenzyDecay) / .01f);
        z.cur = decision.nextAction;
        z.actionPercept = p;
        z.hasActionPercept = true;
        w.zombieGrid.update(static_cast<int>(zi), z.pos, z.alive);
        if (p.preyIdx >= 0 && p.preyIdx < static_cast<int>(w.sv.size())) {
            Survivor& threatened = w.sv[p.preyIdx];
            const std::uint64_t wakeInterval = p.inReach ? 4 : 10;
            if (threatened.alive && (threatened.lastThreatWakeSeconds == 0 ||
                now >= threatened.lastThreatWakeSeconds + wakeInterval)) {
                threatened.lastThreatWakeSeconds = now == 0 ? 1 : now;
                w.scheduleSurvivor(static_cast<std::uint32_t>(p.preyIdx), now + 1, WakeReason::Threat);
            }
        }
        if (actionDuringInterval == ZAction::Attack && actionPercept.preyIdx >= 0 &&
            actionPercept.preyIdx < static_cast<int>(w.sv.size()))
            killSurvivor(w, static_cast<std::uint32_t>(actionPercept.preyIdx));
        if (z.alive) w.scheduleZombie(zi, now + zombieCadence(z, p, now));
    }
    const std::uint64_t bitesThisStep = w.bites - bitesBeforeZombieResolve;
    if (bitesThisStep != w.biteActorsThisStep.size())
        ++w.combat.zombieBiteAuditMismatches;
    std::sort(w.biteActorsThisStep.begin(), w.biteActorsThisStep.end());
    for (std::size_t first = 0; first < w.biteActorsThisStep.size();) {
        std::size_t last = first + 1;
        std::uint64_t distinctAttackers = 1;
        while (last < w.biteActorsThisStep.size() &&
               w.biteActorsThisStep[last].first == w.biteActorsThisStep[first].first) {
            if (w.biteActorsThisStep[last].second == w.biteActorsThisStep[last - 1].second)
                ++w.combat.duplicateZombieBitesOnVictimTick;
            else
                ++distinctAttackers;
            ++last;
        }
        if (distinctAttackers >= 2) {
            ++w.combat.zombieVictimTicksWithMultipleAttackers;
            w.combat.zombieBitesBeyondFirstOnVictimTick += distinctAttackers - 1;
            w.combat.zombieMaxAttackersOnVictimTick = std::max(
                w.combat.zombieMaxAttackersOnVictimTick, distinctAttackers);
        }
        first = last;
    }
    w.phaseTimings.zombieResolveNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - phaseStart).count());

    // Zombie groans are events for nearby survivors too. Wake listeners while
    // the sound is still fresh so an hourly background update cannot miss it.
    for (const std::uint32_t noiseIndex : w.pendingSurvivorWakeNoiseIndices) {
        if (noiseIndex >= w.noises.size()) continue;
        Noise& noise = w.noises[noiseIndex];
        if (!noise.alive || !noise.zombie || !noise.urgent || noise.wokeSurvivors) continue;
        noise.wokeSurvivors = true;
        const float wakeRadius = std::max(8.f, noise.loud * 35.f);
        for (int si : w.survivorGrid.query(noise.pos, wakeRadius, wakeRadius))
            if (si >= 0 && si < static_cast<int>(w.sv.size()) && w.sv[si].alive &&
                dist2(noise.pos, w.sv[si].pos) < wakeRadius * wakeRadius)
                w.scheduleSurvivor(static_cast<std::uint32_t>(si), now + 1, WakeReason::Sound);
    }
    w.pendingSurvivorWakeNoiseIndices.clear();

    compactEventsIfNeeded(w.survivorEvents, w.sv, w.survivorScheduleMetrics);
    compactEventsIfNeeded(w.zombieEvents, w.zb, w.zombieScheduleMetrics);

}
