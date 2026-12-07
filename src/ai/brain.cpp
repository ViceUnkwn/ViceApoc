#include "ai/brain.h"
#include "sim/shelter.h"

// ---------------- SURVIVOR BRAIN ----------------
std::array<float, N_ACTIONS> scoreActions(World& w, const Survivor& s, const Percept& p) {
    const Traits& t = s.t; const Needs& n = s.n;
    std::array<float, N_ACTIONS> sc{};
    float threatCurve = curveSigmoid(p.threat, 0.35f, 10.f);
    float calm = 1.f - p.threat;
    bool householdFood = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
                         dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f && w.loot[s.homeSite].stock > 0;
    bool householdWater = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size()) &&
                          dist2(s.pos, w.loot[s.homeSite].pos) < 3600.f && w.loot[s.homeSite].waterStock > 0;
    bool buildingWater = s.buildingSite >= 0 && s.buildingSite < static_cast<int>(w.loot.size()) &&
                         w.loot[s.buildingSite].waterStock > 0;
    const bool onShift = !s.crisisEvacuating && !s.shelteringFromWork(w.simSeconds) &&
        (s.lifeStatus == LifeStatus::Employed || s.lifeStatus == LifeStatus::Student) &&
        s.workSite >= 0 && s.workSite < static_cast<int>(w.loot.size()) &&
        (s.nightShift ? (w.hourOfDay() >= s.shiftStartHour || w.hourOfDay() < s.shiftEndHour)
                      : (w.hourOfDay() >= s.shiftStartHour && w.hourOfDay() < s.shiftEndHour));
    const bool workplaceNearby = onShift &&
        dist2XY(s.pos, w.loot[s.workSite].pos) <= 2500.f;
    const bool workplaceFood = workplaceNearby && w.loot[s.workSite].stock > 0;
    const bool workplaceWater = workplaceNearby && w.loot[s.workSite].waterStock > 0;
    bool nearbyMeal = p.foodIdx >= 0 && p.foodIdx < static_cast<int>(w.loot.size()) &&
                      w.loot[p.foodIdx].stock > 0 && dist2(s.pos, w.loot[p.foodIdx].pos) < 2500.f;
    float hasFood = (s.food > 0 || householdFood || workplaceFood || nearbyMeal) ? 1.f : 0.f;
    float healthy = s.hp;
    // Household stock is directly available for meals; it should not make a
    // person choose a scavenging trip to their own pantry.
    // lootIdx can legitimately point to a resident's own pantry. The external
    // food target is tracked separately and must still make scavenging viable.
    bool hasLoot = (p.lootIdx >= 0 && p.lootIdx != s.homeSite) || p.foodIdx >= 0 || p.waterIdx >= 0;
    bool hasFoodLoot = p.foodIdx >= 0;
    // Effective nerve: courage, shaken by low morale, boosted by company.
    float crowd = std::min(p.groupSize, 3) / 3.f;
    float nerve = clamp01(t.courage * (0.6f + 0.4f * n.morale) + 0.15f * crowd);

    sc[(int)Action::Flee] = combine({threatCurve, 1.f - nerve * 0.6f, 1.f - 0.5f * t.aggression * healthy})
                            * (1.f + 0.4f * (1.f - n.morale));
    // Melee needs a visible zombie target. Noise and remembered danger can
    // make someone flee or hide, but should not send them swinging at empty
    // space; target investigation can be added as its own action later.
    sc[(int)Action::Fight] = p.zIdx >= 0
        ? combine({curveSigmoid(p.threat, 0.4f, 8.f), 0.2f + 0.8f * nerve,
                   0.3f + 0.7f * t.aggression, curvePow(healthy, 0.7f),
                   p.zombieClose ? 1.f : 0.5f}) * 1.3f
        : 0.f;
    const std::uint8_t zombieFact = outbreakFactBit(OutbreakFact::ZombieThreat);
    const bool knowsZombieThreatDirectly =
        ((s.outbreakKnowledge | p.outbreakKnowledgeLearned) & zombieFact) != 0;
    const std::size_t zombieFactIndex = static_cast<std::size_t>(OutbreakFact::ZombieThreat);
    const float zombieThreatConfidence = knowsZombieThreatDirectly ? 1.f :
        ((s.outbreakRumors & zombieFact) ? s.outbreakFactConfidence[zombieFactIndex] : 0.f);
    // Fighting is credible in proportion to how fast the weapon kills a 1.0 HP
    // zombie: knife ~5 hits, bat ~3, axe ~2, loaded firearm 1-3 shots.
    float weaponConfidence = 1.f;
    switch (s.weapon) {
    case WeaponKind::Knife: weaponConfidence = 1.3f; break;
    case WeaponKind::Bat:   weaponConfidence = 1.6f; break;
    case WeaponKind::Axe:   weaponConfidence = 1.9f; break;
    case WeaponKind::Handgun: case WeaponKind::Shotgun: case WeaponKind::Rifle:
        weaponConfidence = s.ammunition > 0 ? 1.8f : 1.f; break;
    default: break;
    }
    sc[(int)Action::Fight] *= weaponConfidence;
    if (s.buildingSite >= 0 && s.buildingSite < static_cast<int>(w.loot.size()) && p.zIdx >= 0 &&
        w.zb[p.zIdx].buildingSite != s.buildingSite)
        sc[(int)Action::Fight] *= 1.f - .9f * w.loot[s.buildingSite].barricade;
    if (s.weapon == WeaponKind::None && sc[(int)Action::Fight] > 0.f) {
        // A confirmed threat makes an unarmed fistfight less attractive. A
        // rumor shifts the choice in proportion to how believable it seemed.
        const float knowledgePenalty = .72f - .24f * zombieThreatConfidence;
        const float nerveOverride = .18f * t.courage + .16f * t.aggression - .10f * t.caution;
        sc[(int)Action::Fight] *= clamp01(knowledgePenalty + nerveOverride);
    }
    sc[(int)Action::Hide] = combine({curveSigmoid(p.threat, 0.25f, 8.f), t.caution,
                                     1.f - nerve * 0.5f, 1.f - p.allyNearby * 0.3f}) * 0.85f;

    // ---- Shelter: walls and a sealed door change what the sensible reaction is.
    // Someone indoors with the dead outside is better off staying put than
    // walking out through the door, so cover discounts Flee and Fight and
    // lifts Hide; sealing the door is its own action.
    const bool inBuilding = s.buildingSite >= 0 && s.buildingSite < static_cast<int>(w.loot.size());
    const Loot* here = inBuilding ? &w.loot[s.buildingSite] : nullptr;
    const bool zombieInside = inBuilding && p.zIdx >= 0 && p.zIdx < static_cast<int>(w.zb.size()) &&
                              w.zb[p.zIdx].buildingSite == s.buildingSite;
    const float cover = (inBuilding && !zombieInside && !s.inpatient)
        ? clamp01(.08f * shelterSturdiness(here->type) + .85f * here->barricade) : 0.f;
    if (cover > 0.f) {
        sc[(int)Action::Flee] *= 1.f - .85f * cover;
        sc[(int)Action::Hide] = std::max(sc[(int)Action::Hide] * (1.f + .5f * cover),
            curveSigmoid(p.threat, 0.25f, 8.f) * (.35f + .65f * cover) * .9f);
    }
    const float shelterKnowledge = clamp01((p.outbreakAwareness - .12f) / .55f);
    if (inBuilding && !zombieInside && !s.inpatient && canBarricade(here->type)) {
        const float cap = barricadeCap(*here, s.skills[static_cast<int>(Skill::Construction)]);
        const float remaining = clamp01(1.f - here->barricade / std::max(.05f, cap));
        // Immediate danger at the door, or (normalcy bias permitting) enough
        // awareness to shelter in place at home or in the chosen refuge.
        const float immediate = clamp01(p.threat * 1.6f) * (.55f + .45f * std::max(t.caution, .5f));
        const bool atRefuge = s.buildingSite == s.homeSite || s.buildingSite == s.shelterSite;
        const float inPlace = atRefuge ? shelterKnowledge * (.45f + .35f * t.caution) : 0.f;
        sc[(int)Action::Barricade] = std::max(immediate, inPlace) * remaining;
    }
    sc[(int)Action::Eat] = combine({curvePow(n.hunger, 2.f), hasFood, calm});
    const bool hasWaterNow = s.water > 0 || householdWater || buildingWater || workplaceWater;
    const float thirstUrgency = curvePow(n.thirst, 2.f);
    // Hydration reserve is the slow, multi-day need. It must prompt routine
    // drinking before thirst reaches its acute limit, especially for workers
    // away from household taps. Otherwise usable county water stays in wells
    // while people dehydrate between shifts.
    const float hydrationReserveUrgency = clamp01(
        (WATER_RESERVE_MAX_DAYS - s.hydrationReserveDays) / 2.f);
    const bool zombieAtImmediateReach = p.zIdx >= 0 && p.zombieDistance < 12.f;
    // Near-fatal dehydration outranks every errand (farm input trips score up
    // to 0.96), so nobody dies of thirst with water in hand.
    const float emergencyDrinkScore = hasWaterNow && !zombieAtImmediateReach
        ? hydrationReserveUrgency * 0.90f + (s.hydrationReserveDays < 2.f ? .15f : 0.f) : 0.f;
    sc[(int)Action::Drink] = std::max(
        combine({thirstUrgency, hasWaterNow ? 1.f : 0.f, calm}), emergencyDrinkScore);
    sc[(int)Action::Rest] = combine({curvePow(n.fatigue, 2.f), calm, 1.f - 0.5f * n.hunger});

    const int homeStock = s.homeSite >= 0 && s.homeSite < static_cast<int>(w.loot.size())
        ? w.loot[s.homeSite].stock : 0;
    float need = hasFood > 0.f ? n.hunger * 0.7f + t.greed * 0.15f / (1.f + s.food)
                               : 0.6f + 0.4f * n.hunger;
    // A pantry near empty creates a planned restock trip before bodily
    // starvation starts. Reserve loss makes an available store outrank idle
    // routines and commute, even when the resident is still calm.
    int householdSize = 1;
    if (s.householdId >= 0 && s.householdId < static_cast<int>(w.households.size()))
        householdSize = std::max(1, static_cast<int>(w.households[s.householdId].members.size()));
    const int restockThreshold = std::max(6, householdSize * 3);
    const bool dangerKnown = p.threat > .05f;
    const float crisisKnowledge = clamp01((p.outbreakAwareness - .12f) / .55f);
    const float equipmentNeed = dangerKnown && s.weapon == WeaponKind::None
        ? (.60f + .25f * s.t.caution + .15f * s.skills[static_cast<int>(Skill::Security)])
        : (dangerKnown && isFirearm(s.weapon) && s.ammunition < 8
            ? .45f + .35f * (1.f - s.ammunition / 8.f) : 0.f);
    const float crisisEquipmentNeed = s.weapon == WeaponKind::None
        ? crisisKnowledge * (.52f + .20f * s.t.caution +
                             .12f * s.skills[static_cast<int>(Skill::Security)])
        : (isFirearm(s.weapon) && s.ammunition < 8
               ? crisisKnowledge * .45f * (1.f - s.ammunition / 8.f) : 0.f);
    const float medicalNeed = s.medicalItems < 2 && (s.hp < .88f || p.hurtIdx >= 0)
        ? .45f + .45f * (1.f - s.hp) : 0.f;
    const float toolNeed = s.toolItems < 2 &&
        std::max({s.skills[static_cast<int>(Skill::Farming)],
                  s.skills[static_cast<int>(Skill::AnimalCare)],
                  s.skills[static_cast<int>(Skill::Mechanical)],
                  s.skills[static_cast<int>(Skill::Construction)]}) > .35f
        ? .28f + .24f * std::max({s.skills[static_cast<int>(Skill::Farming)],
                                  s.skills[static_cast<int>(Skill::AnimalCare)],
                                  s.skills[static_cast<int>(Skill::Mechanical)],
                                  s.skills[static_cast<int>(Skill::Construction)]}) : 0.f;
    const float waterUrgency = std::max(clamp01((n.thirst - .25f) / .70f),
                                        hydrationReserveUrgency);
    const float waterNeed = !hasWaterNow && s.water < 3 && p.waterIdx >= 0
        ? .45f + .55f * waterUrgency : 0.f;
    const float farmInputNeed = farmNeedsInputRestock(w, s) && p.lootIdx >= 0 &&
        p.lootIdx < static_cast<int>(w.loot.size()) &&
        farmSupplierForWorker(w, s, w.loot[p.lootIdx]) ? 1.f : 0.f;
    if (s.food == 0 && hasFoodLoot && !householdFood) {
        const float pantryUrgency = clamp01((static_cast<float>(restockThreshold) - homeStock) /
                                            static_cast<float>(restockThreshold));
        const float reserveUrgency = clamp01((10.f - s.nutritionReserveDays) / 8.f);
        const float hungerUrgency = clamp01((n.hunger - 0.25f) / 0.55f);
        const float supplyUrgency = std::max({pantryUrgency * 0.85f, reserveUrgency, hungerUrgency});
        need = std::max(need, 0.35f + 0.65f * supplyUrgency);
    }
    if (s.food >= 3) need = 0.f;
    need = std::max({need, equipmentNeed, crisisEquipmentNeed, medicalNeed, toolNeed,
                     waterNeed, farmInputNeed});
    sc[(int)Action::Scavenge] = hasLoot
        ? combine({p.lootNearby * 0.5f + 0.5f * t.greed, need, calm, 1.f - n.fatigue * 0.6f}) * 0.9f : 0.f;
    if (farmInputNeed > 0.f)
        sc[(int)Action::Scavenge] = std::max(sc[(int)Action::Scavenge],
            .96f * (1.f - .9f * p.threat));
    if (crisisEquipmentNeed > 0.f && hasLoot)
        sc[(int)Action::Scavenge] = std::max(sc[(int)Action::Scavenge],
            crisisKnowledge * (.48f + .24f * s.t.caution) * (1.f - .9f * p.threat));

    const Bond* hurtRelationship = p.hurtIdx >= 0
        ? s.findBond(w.sv[p.hurtIdx].entity) : nullptr;
    const float hurtBond = hurtRelationship ? hurtRelationship->closeness : 0.f;
    const float hurtTrust = hurtRelationship ? hurtRelationship->trust : 0.f;
    const float obligation = hurtRelationship ? hurtRelationship->obligation : 0.f;
    const float resentment = hurtRelationship ? hurtRelationship->resentment : 0.f;
    sc[(int)Action::HelpAlly] = combine({p.allyHurt,
                                         t.empathy * (0.25f + 0.30f * hurtBond +
                                             0.25f * hurtTrust + 0.20f * obligation) *
                                             (1.f - 0.65f * resentment),
                                         1.f - p.threat * 0.6f, 0.5f + 0.5f * (1.f - n.hunger)});
    if (p.hurtIdx >= 0 && p.hurtIdx < static_cast<int>(w.sv.size())) {
        const Survivor& injured = w.sv[p.hurtIdx];
        const bool visibleBite = injured.lastBiteSeconds > 0 &&
            w.simSeconds >= injured.lastBiteSeconds &&
            w.simSeconds - injured.lastBiteSeconds < 6 * SECONDS_PER_HOUR &&
            (!injured.hidingWound || injured.infection == Survivor::InfectionState::Symptomatic);
        const std::uint8_t biteFact = outbreakFactBit(OutbreakFact::BiteTransmission);
        const bool knowsBitesSpread =
            ((s.outbreakKnowledge | s.outbreakRumors) & biteFact) != 0;
        if (visibleBite && knowsBitesSpread) {
            const Bond* bond = s.findBond(injured.entity);
            const bool household = s.householdId >= 0 && s.householdId == injured.householdId;
            const float relation = household ? 1.f :
                (bond ? .5f * bond->trust + .5f * bond->obligation : 0.f);
            const float medicalSkill = s.skills[static_cast<int>(Skill::Medical)];
            const float riskAversion = clamp01(.20f + .45f * t.caution +
                .20f * (1.f - t.empathy) + .15f * (1.f - relation) -
                .45f * medicalSkill - .25f * t.empathy);
            const std::size_t biteFactIndex = static_cast<std::size_t>(OutbreakFact::BiteTransmission);
            const bool knowsBiteRiskDirectly =
                ((s.outbreakKnowledge | p.outbreakKnowledgeLearned) & biteFact) != 0;
            const float confidence = knowsBiteRiskDirectly ? 1.f :
                ((s.outbreakRumors & biteFact)
                    ? .35f + .65f * s.outbreakFactConfidence[biteFactIndex] : .45f);
            sc[(int)Action::HelpAlly] *= 1.f - .65f * confidence * riskAversion;
        }
    }
    if (p.shareIdx >= 0 && p.shareIdx < static_cast<int>(w.sv.size()) && s.food >= 2) {
        const Survivor& ally = w.sv[p.shareIdx];
        const Bond* bond = s.findBond(ally.entity);
        const bool household = s.householdId >= 0 && s.householdId == ally.householdId;
        const float trust = bond ? bond->trust : 0.f;
        const float closeness = bond ? bond->closeness : 0.f;
        const float relation = household ? 1.f :
            ((trust >= .65f && closeness >= .25f)
                ? clamp01(.45f + (trust - .65f) * .7f + (closeness - .25f) * .5f) : 0.f);
        const float recipientNeed = ally.food == 0
            ? clamp01(.65f + .35f * ally.n.hunger)
            : (ally.n.hunger > .72f && s.food >= 3 ? .35f : 0.f);
        sc[(int)Action::ShareFood] = 1.05f * p.shareNearby * recipientNeed * relation *
            (.35f + .65f * t.empathy) * (1.f - .35f * t.greed) * (1.f - .85f * p.threat);
    }
    sc[(int)Action::JoinGroup] = p.friendIdx >= 0
        ? combine({1.f - p.allyNearby, t.sociability,
                   0.3f + 0.7f * std::max(n.stress, 1.f - n.morale)}) * 0.7f : 0.f;
    if (p.friendIdx >= 0 && p.friendIdx < static_cast<int>(w.sv.size()) &&
        p.outbreakAwareness > .18f) {
        const Survivor& friendAgent = w.sv[p.friendIdx];
        const bool householdTie = s.householdId >= 0 && s.householdId == friendAgent.householdId;
        const Bond* socialTie = s.findBond(friendAgent.entity);
        const float trust = socialTie ? socialTie->trust : .35f;
        const float regroupNeed = p.outbreakAwareness * (householdTie ? .46f : .20f) *
            (.45f + .55f * t.sociability) * (.65f + .35f * trust) * (1.f - .55f * p.threat);
        sc[(int)Action::JoinGroup] = std::max(sc[(int)Action::JoinGroup], regroupNeed);
    }

    // Explore harder when I need supplies but know of none.
    float needSupplies = hasLoot ? 0.f : (hasFood > 0.f ? 0.3f * n.hunger : 0.7f);
    sc[(int)Action::Explore] = calm * (0.10f + 0.45f * needSupplies);
    const float foodUrgency = clamp01((n.hunger - 0.30f) / 0.70f);
    const float safeFoodUrgency = foodUrgency * clamp01(1.f - 0.8f * p.threat);
    if (!hasFood && safeFoodUrgency > 0.f) {
        if (hasFoodLoot)
            sc[(int)Action::Scavenge] = std::max(sc[(int)Action::Scavenge], 0.55f + 0.40f * safeFoodUrgency);
        else
            sc[(int)Action::Explore] = std::max(sc[(int)Action::Explore], 0.25f + 0.50f * safeFoodUrgency);
    }
    if (!hasWaterNow && s.water < 3 && p.waterIdx >= 0 &&
        (s.hydrationReserveDays < WATER_RESERVE_MIN_DAYS + 1.f || n.thirst > .65f))
        sc[(int)Action::Scavenge] = std::max(sc[(int)Action::Scavenge],
            .55f + .40f * waterUrgency);
    // If every known source is dry, a thirsty survivor must actively search
    // instead of being trapped in routine commute/rest choices. Exploration
    // only seeks more local information; it does not create or reveal stock.
    if (!hasWaterNow && s.water < 2 && p.waterIdx < 0 &&
        (s.hydrationReserveDays < WATER_RESERVE_MIN_DAYS + 4.f || n.thirst > .72f)) {
        const float waterSearchUrgency = clamp01(
            (WATER_RESERVE_MIN_DAYS + 4.f - s.hydrationReserveDays) /
            (WATER_RESERVE_MIN_DAYS + 4.f));
        const float safeSearchScore = (.45f + .40f * waterSearchUrgency) * calm;
        sc[(int)Action::Explore] = std::max(sc[(int)Action::Explore], safeSearchScore);
    }

    if (s.food == 0 && homeStock <= restockThreshold && hasFoodLoot &&
        !householdFood && !workplaceFood && p.threat < 0.55f)
        sc[(int)Action::Scavenge] = std::max(sc[(int)Action::Scavenge],
            0.45f + 0.25f * clamp01((static_cast<float>(restockThreshold) - homeStock) /
                                    static_cast<float>(restockThreshold)));

    const int evacuationSite = evacuationSiteFor(w, s);
    int scheduleTarget = s.crisisEvacuating ? evacuationSite : (!onShift ? s.homeSite : s.workSite);
    if (scheduleTarget >= 0 && scheduleTarget < static_cast<int>(w.loot.size()) &&
        dist2XY(s.pos, w.loot[scheduleTarget].pos) > 100.f)
        // Shift travel is a real schedule commitment. Routine scavenging used
        // to outrank this score, leaving most employees away from work all day.
        // Acute bodily needs and local danger can still interrupt the commute.
        sc[(int)Action::Commute] = (onShift ?
            ((n.hunger > .90f && hasFood > 0.f) || (n.thirst > .90f && hasWaterNow) ||
             s.nutritionReserveDays < 1.f || s.hydrationReserveDays < .5f ? .62f : 1.50f)
            : 0.42f) *
            (1.f - p.threat * 0.85f) * (0.80f + 0.20f * (1.f - n.fatigue));
    // onShift is false while evacuating, so without this the strong leave
    // score vanished the moment the flag flipped and commute fell to 0.42.
    const bool evacuatingAway = s.crisisEvacuating && evacuationSite >= 0 &&
        evacuationSite < static_cast<int>(w.loot.size()) &&
        dist2XY(s.pos, w.loot[evacuationSite].pos) > 100.f;
    if (evacuatingAway || (onShift && p.outbreakAwareness >= .48f)) {
        const float evacuationDrive = evacuationDriveFor(s, p.outbreakAwareness);
        const float leaveWorkScore = clamp01((evacuationDrive - .24f) / .55f) *
                                     (.78f + .22f * s.t.caution) *
                                     (1.f - .75f * p.threat);
        sc[(int)Action::Commute] = std::max(sc[(int)Action::Commute], leaveWorkScore);
    }
    if (onShift && s.workSite >= 0 && s.workSite < static_cast<int>(w.loot.size()) &&
        dist2XY(s.pos, w.loot[s.workSite].pos) <= 100.f) {
        const Loot& workplace = w.loot[s.workSite];
        float roleSkill = 0.f;
        if (workplace.type == SiteType::Farm)
            roleSkill = s.skills[static_cast<int>(Skill::Farming)];
        else if (workplace.type == SiteType::PoultryFarm || workplace.type == SiteType::FarmSupply ||
                 workplace.type == SiteType::VeterinaryClinic)
            roleSkill = s.skills[static_cast<int>(Skill::AnimalCare)];
        else if (workplace.type == SiteType::Hospital || workplace.type == SiteType::Clinic ||
                 workplace.type == SiteType::Pharmacy)
            roleSkill = s.skills[static_cast<int>(Skill::Medical)];
        else if (workplace.type == SiteType::AutoRepair || workplace.type == SiteType::Utility)
            roleSkill = s.skills[static_cast<int>(Skill::Mechanical)];
        else if (workplace.type == SiteType::Lumberyard)
            roleSkill = s.skills[static_cast<int>(Skill::Construction)];
        else
            roleSkill = .25f;
        const bool farmInputsAvailable = workplace.type == SiteType::Farm
            ? workplace.seedStock > 0 || s.seedItems > 0
            : workplace.type == SiteType::PoultryFarm
                ? workplace.livestock > 0 && (workplace.feedStock > 0 || s.feedItems > 0) : true;
        sc[(int)Action::Work] = farmInputsAvailable
            ? (.78f + .22f * roleSkill + .12f * n.morale -
               .15f * n.fatigue - .10f * n.hunger) * (1.f - .9f * p.threat)
            : 0.f;
        const bool foodProducingWork = workplace.type == SiteType::Farm ||
                                       workplace.type == SiteType::PoultryFarm;
        if (foodProducingWork && farmInputsAvailable) {
            // Once the outbreak is understood, capable and cooperative farm
            // workers have a reason to keep producing local food. Immediate
            // nearby danger still suppresses work, while low courage/empathy
            // or farming skill makes the commitment weaker for each person.
            const float crisisKnowledge = clamp01((p.outbreakAwareness - .12f) / .55f);
            const float civicResilience = .20f + .42f * roleSkill +
                                          .19f * s.t.empathy + .19f * s.t.courage;
            const float farmDuty = .62f + .38f * crisisKnowledge * civicResilience;
            const float localSafety = 1.f - .95f * p.threat;
            sc[(int)Action::Work] = std::max(sc[(int)Action::Work], farmDuty * localSafety);
        }
        if (farmInputsAvailable) {
            // Once at work, give a scheduled shift enough persistence to beat
            // routine wandering and non-urgent supply trips. Eating, drinking,
            // recovery, social aid, and danger still interrupt when the person
            // has a real short-term need.
            const bool urgentNeed = n.hunger > .85f || n.thirst > .85f ||
                n.fatigue > .98f || s.nutritionReserveDays < 1.f ||
                s.hydrationReserveDays < .5f;
            const float scheduledWork = urgentNeed ? .68f : 1.22f;
            sc[(int)Action::Work] = std::max(sc[(int)Action::Work],
                                              scheduledWork * (1.f - .95f * p.threat));
        }
    }

    // Shelter commitment. On the way to a refuge the person keeps going even
    // after the zombie drops out of sight; once inside they hold position
    // (no commuting, exploring or errands) until the stay lapses or hunger and
    // thirst force them out. Most people wait for information, not roam.
    const bool seekingRefuge = s.shelterSite >= 0 && s.buildingSite != s.shelterSite &&
                               w.simSeconds < s.shelterSeekUntilSeconds;
    // With a zombie in view the ordinary scores decide (armed people still
    // fight); the commitment only carries the trip once it is out of sight.
    if (seekingRefuge && p.zIdx < 0)
        sc[(int)Action::Flee] = std::max(sc[(int)Action::Flee], 1.7f);
    const bool holdingRefuge = s.shelterSite >= 0 && s.buildingSite == s.shelterSite &&
                               w.simSeconds < s.shelterStayUntilSeconds &&
                               n.hunger < .85f && n.thirst < .85f && s.hydrationReserveDays > 1.f;
    if (holdingRefuge) {
        sc[(int)Action::Commute] = 0.f;
        sc[(int)Action::Explore] = 0.f;
        sc[(int)Action::Work] = 0.f;
        sc[(int)Action::Scavenge] *= .25f;
        sc[(int)Action::JoinGroup] *= .5f;
    }

    // Inpatients stay assigned to their bed while the hospital is calm, eat
    // from hospital stores, and can still flee or fight when danger reaches them.
    if (s.inpatient) {
        sc[(int)Action::Commute] = 0.f;
        sc[(int)Action::Explore] = 0.f;
        sc[(int)Action::Scavenge] = 0.f;
        sc[(int)Action::Work] = 0.f;
        if (p.threat < 0.05f) {
            sc[(int)Action::Flee] = 0.f;
            sc[(int)Action::Fight] = 0.f;
            sc[(int)Action::Hide] = 0.f;
            sc[(int)Action::Rest] = 0.65f;
            sc[(int)Action::Eat] = std::max(sc[(int)Action::Eat], n.hunger * 1.05f);
        }
    }

    if (s.cur != Action::Fight || p.zIdx >= 0)
        sc[(int)s.cur] += 0.12f;                          // momentum
    for (int a = 0; a < N_ACTIONS; ++a)
        sc[a] += (w.randomFor(s.id, w.simSeconds, static_cast<std::uint64_t>(a) + 1) - 0.5f) * 0.08f;
    // Keep stochastic tie-breaking from reviving a targetless Fight action.
    if (p.zIdx < 0) sc[(int)Action::Fight] = -1.f;
    return sc;
}

// ---------------- ZOMBIE BRAIN ----------------
// Every zombie scores its own options from its OWN traits (speed, aggression,
// persistence, herd instinct) so no two behave quite the same.
std::array<float, N_ZACTIONS> scoreZombie(World& w, const Zombie& z, const ZPercept& p) {
    const ZTraits& t = z.t;
    std::array<float, N_ZACTIONS> sc{};
    bool prey = p.preyIdx >= 0;

    sc[(int)ZAction::Attack] = p.inReach ? 1.0f + 0.3f * t.aggression : 0.f;
    sc[(int)ZAction::Chase] = prey ? combine({curveSigmoid(p.preyVisible, 0.12f, 12.f),
                                              0.3f + 0.7f * t.aggression, 0.6f + 0.4f * z.frenzy}) : 0.f;
    sc[(int)ZAction::Investigate] = combine({curveSigmoid(p.noise, 0.30f, 10.f),
                                             0.4f + 0.6f * (1.f - 0.5f * t.aggression)}) * 0.8f;
    sc[(int)ZAction::Hunt] = prey ? 0.f : (p.scent > 0.f
        ? (0.45f + 0.55f * p.scent) * (0.55f + 0.45f * t.persistence)
        : combine({p.memory, 0.3f + 0.7f * t.persistence}) * 0.7f);
    float herdDist = p.herdCount > 0 ? std::sqrt(dist2(z.pos, p.herdPos)) : 0.f;
    sc[(int)ZAction::Herd] = p.herdCount > 0 ? t.herd * clamp01(herdDist / 12.f) * 0.35f : 0.f;
    sc[(int)ZAction::Wander] = 0.15f;

    sc[(int)z.cur] += 0.08f;
    for (int a = 0; a < N_ZACTIONS; ++a)
        sc[a] += (w.randomFor(z.id, w.simSeconds, static_cast<std::uint64_t>(a) + 101) - 0.5f) * 0.06f;
    return sc;
}
