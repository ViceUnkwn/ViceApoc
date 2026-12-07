# Shelter-seeking flee and barricades

Code: `src/sim/shelter.cpp`, the `Flee`/`Barricade` cases in `actions.cpp`, the
shelter block in `brain.cpp`, and door gating in `routeBuilding`.

## Behavior
- **Flee has a destination.** `chooseShelterSite` scores home, workplace, the
  current building and sites within 300-600 m (by fitness). Score is
  `(0.5 sturdiness + 0.5 trust)` (home +0.2), discounted by distance and by
  running toward the threat. Home wins by default; police, hospitals and
  churches win when they are close. With nothing in reach it falls back to the
  old straight-line `moveAway`.
- **Commitment.** The refuge is kept for 15 minutes or until its door is
  already under attack. Out of sight of the zombie the trip still continues
  (Flee scores 1.7). With a zombie in view the normal scores decide, so armed
  survivors still fight.
- **Holding.** Once inside, a person stays (no commute, explore or work) for
  2-8 hours depending on awareness, unless hunger/thirst force them out.
- **Barricade action.** Inside a single-door building (not hospitals) people
  can seal the door: fast to 30%, slower after, capped by building type and
  Construction skill. Triggered by danger at the door or, at home/refuge, by
  crisis awareness (so normalcy bias delays it). Furniture-dragging makes noise.
- **Zombies.** They cannot enter until the barricade is worn down
  (0.0015/s per zombie, x1.3 runner, x3 brute, more when frenzied). A crowd at
  the door breaks it fast. Anyone opening the door (in or out) weakens it x0.6.
- **Cover.** A sealed door discounts Flee and Fight and raises Hide, so people
  inside stop walking out into the zombies at the door.

## Hooks for later patches
- `Survivor::evacuationSite` + `evacuationSiteFor()`: evacuating workers head
  here instead of always home. School pickup and relative reunification only
  need to set it.
- `shelterTrust()` is the "places people trust" table; panic buying and
  hospital crowding can reuse it. `Loot::barricade` has no occupancy count yet,
  so hospitals do not fill up.
- Vehicles: `routeBuilding(... useRoads)` is the single movement entry point.

## Also fixed
`moveToSiteByRoads` snapped agents back onto the road every call, so short
movement steps (fleeing, ~10 s) oscillated ~50 m from the door and never
arrived. Long commute steps masked it. Now an agent already on the road-to-door
leg walks straight to the door.

## Reporting
`shelter:`, `barricades:` and `refuge chosen by type` lines in the periodic
report; events `shelter_sought`, `shelter_reached`, `barricade_raised`,
`barricade_breached`; action `Barricade`.
