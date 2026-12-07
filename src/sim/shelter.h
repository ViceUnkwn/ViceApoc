#pragma once
#include "core/types.h"

// Shelter-seeking and barricading. Fleeing people pick a refuge (home, a place
// they trust, or the nearest sturdy building) instead of running in a straight
// line, and can seal its door so zombies have to break it down. These helpers
// are the hooks later patches build on: family reunification sets
// Survivor::evacuationSite, panic buying and vehicles reuse the trust table.

// 0..1: how well the structure resists a push at the door.
float shelterSturdiness(SiteType type);
// 0..1: how readily frightened people head there (hospital, police, church...).
float shelterTrust(SiteType type);
bool  isShelterSite(SiteType type);   // has an interior people can stand in
bool  canBarricade(SiteType type);    // a single door a few people can seal
// Highest barricade strength this building and builder can reach.
float barricadeCap(const Loot& site, float constructionSkill);

// Resident, employee, or the door is not sealed.
bool  survivorMayShelterAt(const World& w, const Survivor& s, int site);
// Where an evacuating person is going: evacuationSite if set, otherwise home.
int   evacuationSiteFor(const World& w, const Survivor& s);
// Best refuge for someone fleeing now, or -1 when nothing reasonable is in reach.
int   chooseShelterSite(const World& w, const Survivor& s, const Percept& p);
// Hold position in `site` for a while (awareness lengthens the stay).
void  beginSheltering(World& w, Survivor& s, int site);
