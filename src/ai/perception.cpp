#include "ai/perception.h"

// Perception only scans spatially nearby agents, sites and sounds.
namespace {
float planarDist2(Vec a, Vec b) {
    const float dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

bool atBuildingEntrance(const World& w, int buildingId, Vec pos, float radius) {
    return buildingId >= 0 && buildingId < static_cast<int>(w.loot.size()) &&
           planarDist2(pos, w.loot[buildingId].entrancePos) <= radius * radius;
}
}

Percept perceive(World& w, int i) {
    Survivor& s = w.sv[i];
    Percept p;
    const float sight = s.sight();
    float bestZ = 1e9f; int nearZ = 0;
    w.zombieGrid.forEach(s.pos, sight, sight, [&](int k) {
        if (k < 0 || k >= static_cast<int>(w.zb.size()) || !w.zb[k].alive) return;
        const Zombie& z = w.zb[k];
        if (s.buildingSite >= 0 || z.buildingSite >= 0) {
            if (s.buildingSite >= 0 && z.buildingSite == s.buildingSite) {
                // A floor slab blocks sight and direct combat. Stair travel is
                // modeled separately; perception cannot see through the slab.
                if (s.floor != z.floor) return;
            } else if (s.buildingSite >= 0) {
                if (s.floor != 0 || z.buildingSite >= 0 ||
                    !atBuildingEntrance(w, s.buildingSite, z.pos, sight)) return;
            } else {
                if (z.floor != 0 || s.buildingSite >= 0 ||
                    !atBuildingEntrance(w, z.buildingSite, s.pos, sight)) return;
            }
        }
        const float d2 = dist2(s.pos, w.zb[k].pos);
        if (d2 > sight * sight) return;
        if (d2 < 64.f) ++nearZ;
        if (d2 < bestZ) { bestZ = d2; p.zIdx = k; }
    });
    float visible = 0.f;
    if (p.zIdx >= 0) {
        const float d = std::sqrt(bestZ);
        p.zombieDistance = d;
        visible = clamp01(std::max(1.f - d / 22.f, nearZ * .12f));
        p.zombieClose = d < 4.f;
        p.threatPos = w.zb[p.zIdx].pos; p.hasThreatPos = true;
        s.lastThreatPos = p.threatPos; s.lastThreatAge = 0.f;
    }
    float noiseThreat = 0.f; Vec noisePos;
    w.noiseGrid.forEach(s.pos, 40.f, 40.f, [&](int nidx) {
        if (nidx < 0 || nidx >= static_cast<int>(w.noises.size())) return;
        const Noise& n = w.noises[nidx];
        if (!n.alive || n.expiresAt <= w.simSeconds || !n.zombie) return;
        Vec soundPos = n.pos;
        float attenuation = 1.f;
        if (s.buildingSite >= 0 || n.buildingSite >= 0) {
            if (s.buildingSite >= 0 && s.buildingSite == n.buildingSite) {
                if (s.floor != n.floor) {
                    soundPos = w.loot[s.buildingSite].stairwellPos;
                    soundPos.z += static_cast<float>(s.floor) * FLOOR_HEIGHT_M;
                    attenuation = .45f;
                }
            } else if (s.buildingSite >= 0 && n.buildingSite < 0) {
                if (s.floor != 0 || !atBuildingEntrance(w, s.buildingSite, n.pos, 40.f)) return;
                soundPos = w.loot[s.buildingSite].entrancePos;
                attenuation = .5f;
            } else if (s.buildingSite < 0 && n.buildingSite >= 0) {
                if (n.floor != 0 || !atBuildingEntrance(w, n.buildingSite, s.pos, 40.f)) return;
                soundPos = w.loot[n.buildingSite].entrancePos;
                attenuation = .5f;
            } else {
                return;
            }
        }
        const float range = 35.f * n.loud * attenuation;
        const float d = std::sqrt(dist2(s.pos, soundPos));
        if (range > 0.f && d < range) {
            const float value = n.loud * attenuation * (1.f - d / range);
            if (value > noiseThreat) { noiseThreat = value; noisePos = soundPos; }
        }
    });
    const float memory = s.lastThreatAge < 60.f ? .6f * (1.f - s.lastThreatAge / 60.f) : 0.f;
    p.threat = std::max({visible, noiseThreat * .5f, memory});
    if (!p.hasThreatPos) {
        if (memory > 0.f && memory >= noiseThreat * .5f) { p.threatPos = s.lastThreatPos; p.hasThreatPos = true; }
        else if (noiseThreat > 0.f) { p.threatPos = noisePos; p.hasThreatPos = true; }
    }

    // Seeing a moving corpse, hearing nearby zombie activity, or watching a
    // visibly sick/bitten person builds persistent knowledge of the outbreak.
    // Direct evidence is stronger than sound or an uncertain symptom; social
    // contact later carries a weaker rumor signal.
    const float recognitionSkill = .85f + .12f * s.t.awareness +
        .08f * s.skills[static_cast<int>(Skill::Medical)];
    float outbreakCue = p.zIdx >= 0 ? (0.24f + 0.34f * visible) * recognitionSkill : 0.f;
    if (p.zIdx >= 0) {
        p.outbreakEvidence |= crisisEvidenceBit(CrisisEvidence::ZombieSeen);
        p.outbreakEvidenceSource = w.zb[p.zIdx].entity;
        const std::uint8_t zombieFact = outbreakFactBit(OutbreakFact::ZombieThreat);
        if (!(s.outbreakKnowledge & zombieFact)) {
            p.outbreakKnowledgeLearned |= zombieFact;
            p.outbreakKnowledgeSources[static_cast<std::size_t>(OutbreakFact::ZombieThreat)] =
                w.zb[p.zIdx].entity;
        }
    }
    if (noiseThreat > 0.f) {
        outbreakCue = std::max(outbreakCue, 0.035f + 0.10f * noiseThreat);
        p.outbreakEvidence |= crisisEvidenceBit(CrisisEvidence::ZombieHeard);
    }

    float bestAlly = 1e9f, bestHurt = .15f, bestFriend = -1e9f;
    float bestShareScore = 0.f, bestShareDistance = 1e9f;
    w.survivorGrid.forEach(s.pos, 40.f, 40.f, [&](int j) {
        if (j == i || j < 0 || j >= static_cast<int>(w.sv.size()) || !w.sv[j].alive) return;
        const Survivor& other = w.sv[j];
        if ((s.buildingSite >= 0 || other.buildingSite >= 0) &&
            !(s.buildingSite >= 0 && s.buildingSite == other.buildingSite && s.floor == other.floor)) return;
        const float d2 = dist2(s.pos, w.sv[j].pos);
        if (d2 > 1600.f) return;
        const float d = std::sqrt(d2);
        if (d2 < 225.f) ++p.groupSize;
        if (d2 < 625.f && d2 < bestAlly) { bestAlly = d2; p.allyIdx = j; }
        float hurt = 1.f - other.hp;
        const bool recentBite = other.lastBiteSeconds > 0 && w.simSeconds >= other.lastBiteSeconds &&
                                w.simSeconds - other.lastBiteSeconds < 4 * SECONDS_PER_HOUR;
        if (other.infection == Survivor::InfectionState::Symptomatic) {
            outbreakCue = std::max(outbreakCue, .18f);
            p.outbreakEvidence |= crisisEvidenceBit(CrisisEvidence::SymptomSeen);
            if (!p.outbreakEvidenceSource) p.outbreakEvidenceSource = other.entity;

            const std::uint8_t biteFact = outbreakFactBit(OutbreakFact::BiteTransmission);
            if (!(s.outbreakKnowledge & biteFact) &&
                !(p.outbreakKnowledgeLearned & biteFact) &&
                s.witnessedBiteOf(other.entity, w.simSeconds, 12 * SECONDS_PER_HOUR)) {
                const float medical = s.skills[static_cast<int>(Skill::Medical)];
                const float awarenessSkill = s.skills[static_cast<int>(Skill::Awareness)];
                const float inferenceChance = clamp01(.30f + .45f * medical +
                                                       .25f * awarenessSkill);
                const float inferenceRoll = w.randomFor(s.entity.value, other.entity.value,
                                                         0x424954455452414eULL);
                if (inferenceRoll < inferenceChance) {
                    p.outbreakKnowledgeLearned |= biteFact;
                    p.outbreakKnowledgeSources[static_cast<std::size_t>(OutbreakFact::BiteTransmission)] =
                        other.entity;
                }
            }
        } else if (recentBite && !other.hidingWound) {
            outbreakCue = std::max(outbreakCue, .12f);
            p.outbreakEvidence |= crisisEvidenceBit(CrisisEvidence::BiteSeen);
            if (!p.outbreakEvidenceSource) p.outbreakEvidenceSource = other.entity;
        }
        if (recentBite && !(other.hidingWound &&
                            other.infection == Survivor::InfectionState::Incubating))
            hurt = std::max(hurt, .55f);
        if (other.infection == Survivor::InfectionState::Symptomatic)
            hurt = std::max(hurt, .75f);
        if (d2 < 225.f && hurt > bestHurt) { bestHurt = hurt; p.hurtIdx = j; }
        const Bond* relationship = s.findBond(other.entity);
        if (relationship) {
            const bool establishedTie = (relationship->flags &
                (RelationshipFamily | RelationshipFriend | RelationshipPartner |
                 RelationshipParent | RelationshipChild | RelationshipSibling)) != 0;
            if (establishedTie || relationship->familiarity >= .08f) {
                const float friendScore = .38f * relationship->closeness +
                    .28f * relationship->trust + .24f * relationship->familiarity +
                    .10f * relationship->obligation - .30f * relationship->fear -
                    .40f * relationship->resentment - .01f * d;
                if (friendScore > bestFriend) { bestFriend = friendScore; p.friendIdx = j; }
            }
        }
        if (s.food >= 2 && d2 < 625.f) {
            const bool householdTie = s.householdId >= 0 && s.householdId == other.householdId;
            const float trust = relationship ? relationship->trust : 0.f;
            const float closeness = relationship ? relationship->closeness : 0.f;
            const float tieStrength = householdTie ? 1.f :
                ((trust >= .65f && closeness >= .25f)
                    ? clamp01(.45f + (trust - .65f) * .7f + (closeness - .25f) * .5f)
                    : 0.f);
            const bool needsFood = other.food == 0 ||
                (other.food < 2 && other.n.hunger > .72f && s.food >= 3);
            if (tieStrength > 0.f && needsFood) {
                const float recipientNeed = other.food == 0
                    ? clamp01(.65f + .35f * other.n.hunger) : .35f;
                const float proximity = clamp01(1.f - d / 25.f);
                const float shareScore = tieStrength * recipientNeed * proximity;
                if (shareScore > bestShareScore) {
                    bestShareScore = shareScore;
                    bestShareDistance = d2;
                    p.shareIdx = j;
                }
            }
        }
    });
    if (outbreakCue > 0.f)
        s.outbreakAwareness = clamp01(s.outbreakAwareness + outbreakCue *
                                      (1.f - s.outbreakAwareness));
    p.outbreakAwareness = s.outbreakAwareness;
    p.allyNearby = p.allyIdx >= 0 ? clamp01(1.f - std::sqrt(bestAlly) / 15.f) : 0.f;
    p.allyHurt = p.hurtIdx >= 0 ? bestHurt : 0.f;
    p.shareNearby = p.shareIdx >= 0 ? clamp01(1.f - std::sqrt(bestShareDistance) / 25.f) : 0.f;

    const bool activelySearchingForWater =
        s.water < 2 && (s.n.thirst > .50f ||
                       s.hydrationReserveDays < WATER_RESERVE_MIN_DAYS + 4.f);
    const bool activelySearchingForFood = s.food < 2 &&
        (s.n.hunger > .30f || s.nutritionReserveDays < 10.f);
    const float siteDiscoveryRadius =
        (activelySearchingForWater || activelySearchingForFood) ? 250.f : 150.f;
    int visibleWaterSite = -1;
    float visibleWaterDistance = 1e30f;
    int visibleFoodSite = -1;
    float visibleFoodDistance = 1e30f;
    w.siteGrid.forEach(s.pos, siteDiscoveryRadius, 24.f, [&](int site) {
        if (site < 0 || site >= static_cast<int>(w.loot.size())) return;
        const float siteDistance = dist2(s.pos, w.loot[site].pos);
        if ((w.loot[site].stock > 0 || w.loot[site].medicalStock > 0 ||
             w.loot[site].toolStock > 0 || w.loot[site].weaponStock > 0 ||
             w.loot[site].ammunitionStock > 0 || w.loot[site].buildingMaterialStock > 0 ||
             w.loot[site].waterStock > 0 || w.loot[site].seedStock > 0 ||
             w.loot[site].feedStock > 0) &&
            siteDistance < siteDiscoveryRadius * siteDiscoveryRadius) {
            s.learnLoot(site);
            if (w.loot[site].waterStock > 0) {
                if (w.loot[site].type == SiteType::WaterSource ||
                    w.loot[site].type == SiteType::Utility)
                    s.learnWaterSite(site);
                if (siteDistance < visibleWaterDistance) {
                    visibleWaterDistance = siteDistance;
                    visibleWaterSite = site;
                }
            }
            if (site != s.homeSite && w.loot[site].stock > 0) {
                if (w.loot[site].type != SiteType::Home) s.learnFoodSite(site);
                if (siteDistance < visibleFoodDistance) {
                    visibleFoodDistance = siteDistance;
                    visibleFoodSite = site;
                }
            }
        }
    });
    float bestSiteUtility = -1.f;
    float bestSite = 1e30f;
    float bestFoodSite = 1e30f;
    float bestWaterSite = 1e30f;
    int nearestFarmInputSite = -1;
    float nearestFarmInputDistance = 1e30f;
    if (s.cur == Action::Scavenge && s.foodTargetSite >= 0 &&
        s.foodTargetSite < static_cast<int>(w.loot.size()) && w.loot[s.foodTargetSite].stock > 0 &&
        s.foodTargetSite != s.homeSite &&
        !(s.foodTargetSite == s.foodFailedSite && w.simSeconds < s.foodRetryAfterSeconds)) {
        p.foodIdx = s.foodTargetSite;
        bestFoodSite = dist2(s.pos, w.loot[s.foodTargetSite].pos);
    } else if (s.foodTargetSite >= 0 &&
               (s.foodTargetSite >= static_cast<int>(w.loot.size()) ||
                w.loot[s.foodTargetSite].stock <= 0 || s.cur != Action::Scavenge)) {
        s.foodTargetSite = -1;
        s.foodPlanStartedSeconds = 0;
    }
    if (s.cur == Action::Scavenge && s.waterTargetSite >= 0 &&
        s.waterTargetSite < static_cast<int>(w.loot.size()) &&
        w.loot[s.waterTargetSite].waterStock > 0 && s.water < 6) {
        p.waterIdx = s.waterTargetSite;
        bestWaterSite = dist2(s.pos, w.loot[s.waterTargetSite].pos);
    } else if (s.waterTargetSite >= 0 &&
               (s.waterTargetSite >= static_cast<int>(w.loot.size()) ||
                w.loot[s.waterTargetSite].waterStock <= 0 || s.water >= 6 ||
                s.cur != Action::Scavenge)) {
        s.waterTargetSite = -1;
    }
    int stickyFarmInputSite = -1;
    if (s.cur == Action::Scavenge && s.farmInputTargetSite >= 0 &&
        s.farmInputTargetSite < static_cast<int>(w.loot.size()) &&
        farmNeedsInputRestock(w, s) &&
        farmSupplierForWorker(w, s, w.loot[s.farmInputTargetSite])) {
        stickyFarmInputSite = s.farmInputTargetSite;
        p.lootIdx = stickyFarmInputSite;
        bestSite = dist2(s.pos, w.loot[stickyFarmInputSite].pos);
        bestSiteUtility = 1e6f;
    } else if (s.farmInputTargetSite >= 0) {
        s.farmInputTargetSite = -1;
    }
    for (int site : s.knownLoot) {
        if (site < 0 || site >= static_cast<int>(w.loot.size())) continue;
        if (site == s.foodFailedSite && w.simSeconds < s.foodRetryAfterSeconds) continue;
        const Loot& l = w.loot[site];
        const float d2 = dist2(s.pos, l.pos);
        if (farmNeedsInputRestock(w, s) && farmSupplierForWorker(w, s, l) &&
            d2 < nearestFarmInputDistance) {
            nearestFarmInputSite = site;
            nearestFarmInputDistance = d2;
        }
        // foodIdx is the nearest external resupply location. The home pantry
        // is checked independently by the brain and Eat action; letting it
        // occupy this slot hid the next grocery/store until the pantry hit 0.
        if (p.foodIdx < 0 && site != s.homeSite && l.stock > 0 && d2 < bestFoodSite) {
            bestFoodSite = d2;
            p.foodIdx = site;
        }
        if (p.waterIdx < 0 && site != s.homeSite && l.waterStock > 0 && s.water < 6 &&
            d2 < bestWaterSite) {
            bestWaterSite = d2;
            p.waterIdx = site;
        }
        if (site == s.homeSite) continue;
        float interest = 0.f;
        if (l.stock > 0 && s.food < 6)
            interest = std::max(interest, .25f + .55f * s.n.hunger + .20f / (1.f + s.food));
        if ((p.threat > .05f || s.outbreakAwareness > .20f) &&
            (s.weapon == WeaponKind::None ? (l.weaponStock > 0 || l.meleeStock > 0)
                                          : (isMelee(s.weapon) && l.weaponStock > 0)))
            interest = std::max(interest, .72f + .16f * s.t.caution + .12f * s.skills[static_cast<int>(Skill::Security)]);
        if ((p.threat > .03f || s.outbreakAwareness > .20f) &&
            isFirearm(s.weapon) && s.ammunition < 12 && l.ammunitionStock > 0)
            interest = std::max(interest, .66f + .24f * (1.f - s.ammunition / 12.f));
        if (l.medicalStock > 0 && s.medicalItems < 2 && (s.hp < .9f || p.hurtIdx >= 0 ||
            s.skills[static_cast<int>(Skill::Medical)] > .55f))
            interest = std::max(interest, .58f + .30f * (1.f - s.hp));
        const float toolSkill = std::max({s.skills[static_cast<int>(Skill::Farming)],
            s.skills[static_cast<int>(Skill::AnimalCare)], s.skills[static_cast<int>(Skill::Mechanical)],
            s.skills[static_cast<int>(Skill::Construction)]});
        if (l.toolStock > 0 && s.toolItems < 2 && toolSkill > .35f)
            interest = std::max(interest, .42f + .30f * toolSkill);
        if (l.waterStock > 0 && s.water < 6 &&
            (s.n.thirst > .30f || s.hydrationReserveDays < WATER_RESERVE_MAX_DAYS)) {
            const float waterUrgency = std::max(s.n.thirst,
                clamp01((WATER_RESERVE_MAX_DAYS - s.hydrationReserveDays) / WATER_RESERVE_MAX_DAYS));
            interest = std::max(interest, .28f + .70f * waterUrgency);
        }
        if (farmNeedsInputRestock(w, s) && farmSupplierForWorker(w, s, l))
            interest = std::max(interest, .95f);
        if (interest <= 0.f) continue;
        const float siteUtility = interest / (1.f + std::sqrt(d2) / 1800.f);
        if (siteUtility > bestSiteUtility) {
            bestSiteUtility = siteUtility;
            p.lootIdx = site;
            bestSite = d2;
        }
    }
    // Essential water-location memory has its own compact list. Unlike the
    // general 96-site memory, discovering a new stocked well cannot fail just
    // because ordinary place knowledge and gossip filled their cap.
    const bool stickyWaterTarget = s.cur == Action::Scavenge &&
        s.waterTargetSite >= 0 && p.waterIdx == s.waterTargetSite;
    const bool stickyFoodTarget = s.cur == Action::Scavenge &&
        s.foodTargetSite >= 0 && p.foodIdx == s.foodTargetSite;
    if (!stickyFoodTarget && s.food < 6) {
        if (p.foodIdx < 0 && s.food == 0 &&
            (s.n.hunger > .30f || s.nutritionReserveDays < 10.f)) {
            for (const int site : s.knownFoodSites) {
                if (site < 0 || site >= static_cast<int>(w.loot.size()) || site == s.homeSite ||
                    (site == s.foodFailedSite && w.simSeconds < s.foodRetryAfterSeconds) ||
                    w.loot[site].stock <= 0) continue;
                const float d2 = dist2(s.pos, w.loot[site].pos);
                if (d2 < bestFoodSite) {
                    bestFoodSite = d2;
                    p.foodIdx = site;
                }
            }
        }
        if (visibleFoodSite >= 0 && visibleFoodDistance < bestFoodSite) {
            bestFoodSite = visibleFoodDistance;
            p.foodIdx = visibleFoodSite;
        }
    }
    if (!stickyWaterTarget && s.water < 6) {
        for (const int site : s.knownWaterSites) {
            if (site < 0 || site >= static_cast<int>(w.loot.size()) || site == s.homeSite ||
                w.loot[site].waterStock <= 0) continue;
            const float d2 = dist2(s.pos, w.loot[site].pos);
            if (d2 < bestWaterSite) {
                bestWaterSite = d2;
                p.waterIdx = site;
            }
        }
        // Seeing stocked water nearby is actionable even when the general
        // site-memory list is full. Utility and well locations are retained
        // in the separate water memory; small business caches need not be.
        if (visibleWaterSite >= 0 && visibleWaterDistance < bestWaterSite) {
            bestWaterSite = visibleWaterDistance;
            p.waterIdx = visibleWaterSite;
        }
    }
    if (stickyFarmInputSite < 0 && nearestFarmInputSite >= 0) {
        p.lootIdx = nearestFarmInputSite;
        bestSite = nearestFarmInputDistance;
    }
    if (p.lootIdx >= 0) p.lootNearby = clamp01(1.f - std::sqrt(bestSite) / 1500.f);
    if (p.foodIdx >= 0) p.foodNearby = clamp01(1.f - std::sqrt(bestFoodSite) / 1500.f);
    // Critical dehydration with nothing carried: walk home to a stocked tap
    // instead of chasing a distant or dry site. Deliberately narrow so routine
    // errands and commutes are untouched.
    if (s.water < 1 && s.hydrationReserveDays < 2.f && s.homeSite >= 0 &&
        s.homeSite < static_cast<int>(w.loot.size()) && w.loot[s.homeSite].waterStock > 0 &&
        dist2(s.pos, w.loot[s.homeSite].pos) >= 3600.f) {
        p.waterIdx = s.homeSite;
        bestWaterSite = dist2(s.pos, w.loot[s.homeSite].pos);
    }
    if (p.waterIdx >= 0) p.waterNearby = clamp01(1.f - std::sqrt(bestWaterSite) / 1500.f);
    return p;
}

ZPercept zperceive(World& w, int zi) {
    Zombie& z = w.zb[zi];
    ZPercept p;
    float best = 1e30f;
    const float queryRadius = z.buildingSite >= 0 ? 80.f : z.t.sight * 1.2f;
    const float queryHeight = z.buildingSite >= 0
        ? std::max(z.t.sight * 1.2f, 30.f) : z.t.sight * 1.2f;
    w.survivorGrid.forEach(z.pos, queryRadius, queryHeight, [&](int j) {
        if (j < 0 || j >= static_cast<int>(w.sv.size())) return;
        const Survivor& s = w.sv[j];
        if (!s.alive) return;
        bool needsStairs = false;
        bool needsEntrance = false;
        if (z.buildingSite >= 0 || s.buildingSite >= 0) {
            if (z.buildingSite >= 0 && z.buildingSite == s.buildingSite) {
                if (z.floor != s.floor) {
                    const Loot& building = w.loot[z.buildingSite];
                    const Vec center = building.pos;
                    if (std::abs(z.pos.x - center.x) > 40.f || std::abs(z.pos.y - center.y) > 40.f ||
                        std::abs(s.pos.x - center.x) > 40.f || std::abs(s.pos.y - center.y) > 40.f) return;
                    needsStairs = true;
                }
            } else if (z.buildingSite < 0 && s.buildingSite >= 0) {
                if (s.floor != 0 || !atBuildingEntrance(w, s.buildingSite, z.pos, z.t.sight)) return;
                needsEntrance = true;
            } else if (z.buildingSite >= 0 && s.buildingSite < 0) {
                if (z.floor != 0 || !atBuildingEntrance(w, z.buildingSite, s.pos, z.t.sight)) return;
                needsEntrance = true;
            } else {
                // Separate interiors do not have open sightlines between them.
                return;
            }
        }
        const float sight = z.t.sight * (s.cur == Action::Hide ? .45f : 1.f) *
                            ((s.cur == Action::Flee || s.cur == Action::Fight) ? 1.15f : 1.f);
        const float d2 = needsStairs ? planarDist2(z.pos, s.pos) + FLOOR_HEIGHT_M * FLOOR_HEIGHT_M
                                     : dist2(z.pos, s.pos);
        const float visibleDistance = needsEntrance ? std::sqrt(planarDist2(z.pos, s.pos))
                                                    : std::sqrt(dist2(z.pos, s.pos));
        if ((needsStairs || visibleDistance <= sight) && d2 < best) {
            best = d2;
            p.preyIdx = j;
            p.preyBuilding = s.buildingSite;
            p.preyFloor = s.floor;
            p.preyNeedsStairs = needsStairs;
            p.preyNeedsEntrance = needsEntrance;
        }
    });
    if (p.preyIdx >= 0) {
        p.preyPos = w.sv[p.preyIdx].pos;
        const float d = std::sqrt(dist2(z.pos, p.preyPos));
        p.preyVisible = p.preyNeedsStairs ? .12f : std::max(.1f, 1.f - d / z.t.sight);
        p.inReach = !p.preyNeedsStairs && !p.preyNeedsEntrance && d < 1.2f;
        z.target = p.preyPos; z.hasTarget = true; z.targetAge = 0.f;
    } else {
        // Zombies track a weak human scent/activity trail beyond visual range.
        // This lets them search populated neighborhoods without granting
        // perfect long-range sight or scanning the entire county population.
        // Follow a fading neighborhood-scale trail. A few hundred meters left
        // isolated zombies blind in the county map, where homes can be spread
        // across multi-kilometer town footprints.
        // Fresh activity/scent is a neighborhood clue, not county-wide
        // omniscience. Long-range gathering should come from loud events.
        // Ordinary human presence is a weak close-range odor cue. Activity
        // (running, fighting, travelling) and injury are much easier for a
        // zombie to track. The old 500 m range with a strong idle signal made
        // the entire county a connected chain of perfect human beacons.
        constexpr float scentRange = 120.f;
        float bestScent = 0.f;
        // Use the coarse 500 m scent index for county-scale agent positions;
        // tactical sight and combat still use the finer grids.
        w.scentGrid.forEach(z.pos, scentRange, 8.f, [&](int j) {
            if (j < 0 || j >= static_cast<int>(w.sv.size())) return;
            const Survivor& s = w.sv[j];
            if (!s.alive) return;
            Vec scentPos = s.pos;
            int scentBuilding = s.buildingSite;
            std::uint8_t scentFloor = s.floor;
            bool needsDoor = false;
            float attenuation = 1.f;
            if (z.buildingSite >= 0 || s.buildingSite >= 0) {
                if (z.buildingSite >= 0 && z.buildingSite == s.buildingSite) {
                    needsDoor = z.floor != s.floor;
                } else if (z.buildingSite < 0 && s.buildingSite >= 0) {
                    if (s.buildingSite >= static_cast<int>(w.loot.size())) return;
                    scentPos = w.loot[s.buildingSite].entrancePos;
                    scentPos.z = w.loot[s.buildingSite].pos.z;
                    needsDoor = true;
                    attenuation = .55f;
                } else if (z.buildingSite >= 0 && s.buildingSite < 0) {
                    if (z.buildingSite >= static_cast<int>(w.loot.size())) return;
                    scentPos = w.loot[z.buildingSite].entrancePos;
                    scentPos.z = w.loot[z.buildingSite].pos.z;
                    scentBuilding = -1;
                    scentFloor = 0;
                    needsDoor = true;
                    attenuation = .55f;
                } else {
                    return; // separate buildings block the scent trail
                }
            }
            const float distance = std::sqrt(dist2(z.pos, scentPos));
            if (distance >= scentRange) return;
            float activity = .12f;
            if (s.cur == Action::Flee || s.cur == Action::Fight || s.cur == Action::Scavenge)
                activity = .85f;
            else if (s.cur == Action::Explore || s.cur == Action::Commute)
                activity = .55f;
            else if (s.cur == Action::Hide)
                activity = .03f;
            if (s.hp < .7f) activity = std::min(1.f, activity * 1.8f);
            const float signal = activity * attenuation * (1.f - distance / scentRange);
            if (signal > bestScent) {
                bestScent = signal;
                p.scentIdx = j;
                p.scentPos = scentPos;
                p.scentBuilding = scentBuilding;
                p.scentFloor = scentFloor;
                p.scentNeedsDoor = needsDoor;
            }
        });
        p.scent = bestScent;
        if (p.scentIdx >= 0) {
            z.target = p.scentPos;
            z.hasTarget = true;
            z.targetAge = 0.f;
        }
    }
    w.noiseGrid.forEach(z.pos, 55.f, 55.f, [&](int nidx) {
        if (nidx < 0 || nidx >= static_cast<int>(w.noises.size())) return;
        const Noise& n = w.noises[nidx];
        if (!n.alive || n.expiresAt <= w.simSeconds || n.zombie) return;
        Vec soundPos = n.pos;
        float attenuation = 1.f;
        bool needsDoor = false;
        if (z.buildingSite >= 0 || n.buildingSite >= 0) {
            if (z.buildingSite >= 0 && z.buildingSite == n.buildingSite) {
                if (z.floor != n.floor) {
                    const Loot& building = w.loot[z.buildingSite];
                    soundPos = building.stairwellPos;
                    soundPos.z += static_cast<float>(z.floor) * FLOOR_HEIGHT_M;
                    needsDoor = true;
                    attenuation = .45f;
                }
            } else if (z.buildingSite < 0 && n.buildingSite >= 0) {
                if (n.buildingSite >= static_cast<int>(w.loot.size()) || n.floor != 0 ||
                    !atBuildingEntrance(w, n.buildingSite, z.pos, 55.f)) return;
                soundPos = w.loot[n.buildingSite].entrancePos;
                attenuation = .5f;
                needsDoor = true;
            } else if (z.buildingSite >= 0 && n.buildingSite < 0) {
                if (z.floor != 0 || !atBuildingEntrance(w, z.buildingSite, n.pos, 55.f)) return;
                soundPos = w.loot[z.buildingSite].entrancePos;
                needsDoor = true;
                attenuation = .5f;
            } else {
                return;
            }
        }
        const float range = z.t.hearing * 30.f * n.loud * attenuation;
        const float d = std::sqrt(dist2(z.pos, soundPos));
        if (range > 0.f && d < range) {
            const float value = n.loud * attenuation * (1.f - d / range);
            if (value > p.noise) {
                p.noise = value;
                p.noisePos = soundPos;
                p.noiseBuilding = n.buildingSite;
                p.noiseFloor = n.floor;
                p.noiseNeedsDoor = needsDoor;
            }
        }
    });
    Vec center{};
    w.zombieGrid.forEach(z.pos, 16.f, 16.f, [&](int k) {
        if (k == zi || k < 0 || k >= static_cast<int>(w.zb.size()) || !w.zb[k].alive) return;
        if (z.buildingSite != w.zb[k].buildingSite ||
            (z.buildingSite >= 0 && z.floor != w.zb[k].floor)) return;
        if (dist2(z.pos, w.zb[k].pos) < 225.f) { ++p.herdCount; center.x += w.zb[k].pos.x; center.y += w.zb[k].pos.y; }
    });
    if (p.herdCount) p.herdPos = {center.x / p.herdCount, center.y / p.herdCount};
    const float horizon = 20.f + 100.f * z.t.persistence;
    p.memory = z.hasTarget ? clamp01(1.f - z.targetAge / horizon) : 0.f;
    p.memory = std::max(p.memory, p.scent);
    return p;
}
