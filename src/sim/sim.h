#pragma once
#include "core/types.h"
World  makeWorld(unsigned seed, int survivors, int zombies, int lootSpots);
World  makeCountyWorld(unsigned seed, int population = DEFAULT_COUNTY_POPULATION,
                       GroundZeroOrigin origin = GroundZeroOrigin::Hospital,
                       int indexCases = 0, bool outbreakEnabled = true,
                       std::uint64_t outbreakDelaySeconds = 0, bool supplyEnabled = true);
void   seedDelayedOutbreak(World& w); // seeds index cases at w.simSeconds (see outbreakPending)
Zombie makeZombie(World& w, Vec pos, ZType type, float survivorFitness = -1.f);
void   step(World& w, std::uint64_t stopAt = UINT64_MAX); // jump to the next event or stopAt
void   writeMapSvg(const World& w, const char* path, bool showPopulation = false);
