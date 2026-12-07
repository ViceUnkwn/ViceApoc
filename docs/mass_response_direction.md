# Mass-response direction: from shelter-in-place to a whole county reacting

Shelter-seeking flee, barricades and the road-router fix (`docs/shelter.md`) are
the baseline. This document says where that grows: how a county of ordinary
people finds out, decides, shops, travels, loots, regroups and comes home, and
how we build it without a rewrite. It extends the behavior contract and build
order in `docs/hybrid_engine_direction.md`; it does not replace them.

## Realism rules

These are priors taken from disaster research, not data about zombies. A lethal
outbreak is outside what the literature covers, so every number below is an
assumption to calibrate, and each subsystem lists what to measure.

1. **No instant reactions.** People go through hear, understand, believe,
   confirm, personalize, decide, prepare, act. The gap between the first alert
   and the first protective action is normal, not a bug. Much of it is
   "milling": asking family, neighbors and coworkers whether the warning is
   real. Reuniting with intimates and preparing to leave add further delay.
2. **The household decides.** Families receive warnings together, confirm them
   with each other, and put family obligations ahead of work duty. One person
   leaves a post to fetch a child; a whole household does not leave because one
   member panicked.
3. **Prosocial by default.** Panic flight and widespread looting are the
   popular image, not the usual finding. People mostly act rationally and
   cooperate. Looting and conflict should be a minority behavior that grows with
   scarcity, collapsed institutions, low trust and desperation, and never a
   default switch.
4. **People outside the danger leave too.** In Hurricane Rita about 40% of
   residents outside the evacuation zones left anyway ("shadow evacuees"), and
   they caused much of the congestion. Awareness and fear, not distance to the
   threat, decide who goes.
5. **Roads are the bottleneck and a hazard.** In Rita, 107 evacuees died during
   the evacuation, many times the number killed by the storm itself. Travel
   took 18 to 24 hours against 6 to 8 in a better-managed evacuation, with fuel
   shortages and heat. Congestion, fuel, breakdowns and stalled traffic must be
   able to kill people.
6. **Individuals, not a global mode.** As in the existing behavior contract,
   the county changes because each person learns, decides and acts, with traits,
   relationships, skills and obligations shaping the response.

## The timeline we are modeling

| Stage | What people do | Main gap in the code today |
|---|---|---|
| Something is off | Check phones and news, call family, top up fuel and groceries | Awareness only spreads by contact, witnessing and personal evidence. No broadcast, phone or media channel |
| Believing it | Confirm with others, panic-buy, withdraw cash, try to reach loved ones | Shopping is an abstract per-household roll every 6 hours. No individual trips, queues or stockouts from demand |
| Stay or go | Household decision. Prepared and rural households tend to stay; households with somewhere to go leave | No household decision. Evacuation fires only for workers on shift who are away from home, and only toward home |
| Going | Load up, join the roads, jams form, fuel runs out, some turn back | No vehicle entity. `Survivor::fuelUnits` and the driving skill exist but are unused for travel |
| Breakdown | Shelves empty, some break in, others defend what they have | Scavenging exists. No theft, defense of a stash or loss of trust in neighbors |
| Regrouping | Return home, collect children and relatives at school, search for loved ones | `Survivor::evacuationSite` exists but nothing sets it. Students walk home alone |

## Subsystems

Each subsystem lists its model, the existing hooks it uses, and what to measure.

### 1. Information and alerts
- **Model:** a county alert level driven by what has actually happened (first
  deaths, hospital overload, official response), plus channels with different
  reach and credibility: word of mouth (exists), phone calls between household
  and relatives, local media and public warnings. Officials may be wrong, late
  or silent. Longer, clearer warnings shorten milling; contradictory ones
  lengthen it.
- **Per person:** extend the evidence and rumor model with a confirmation step
  so the time from first alert to first protective action is a distribution.
- **Hooks:** `recordOutbreakEvidence`, `recordOutbreakFact`, `CrisisEvidence`
  (add alert and call evidence), `share()` in `sim.cpp`, relationship trust.
- **Measure:** time from first alert to first protective action; share of the
  county aware by hour; share who confirmed before acting.

### 2. Household decision
- **Model:** the household head (`Household::headMember`) and partner confirm,
  then choose stay, go or reunify first. Inputs: awareness, supplies at home,
  `Household::prepper`, relatives elsewhere, children's whereabouts, vehicle,
  fuel, health, pets later. Members follow the household plan unless duty or
  traits override.
- **Hooks:** `Household`, `householdRoles`, `Relationship*` flags,
  `evacuationSite`.
- **Measure:** stay/go split by household type; how many households split up.

### 3. Reunification
- **Model:** parents go to children (school during 08:00 to 15:00, otherwise
  wherever the child is), partners and relatives regroup at the household's
  chosen site, then the group heads for refuge. The trip is discounted by
  threat and distance, so cautious people hesitate and strongly bonded or
  high-empathy people go anyway. Students not collected shelter at the school.
- **Hooks:** `Survivor::evacuationSite` and `evacuationSiteFor()`,
  `LifeStatus::Student` with `workSite` as the school, `crisisEvacuating`,
  `beginSheltering`, `shelterTrust()`.
- **Measure:** share of children reunited and time to reunite; deaths on
  reunification trips; parents who never reach school.

### 4. Panic buying and stores
- **Model:** individual store trips driven by awareness, household stock and
  trust in supply. Demand drains `Loot::stock` and shelves can empty. Crowded
  stores add a risk of conflict and exposure. Stores close when staff stop
  attending, which the supply chain already models. Hoarding is bounded by
  what a household can carry and store.
- **Hooks:** `tickSupplyChain` and `shoppingTripChancePerTick` in `supply.cpp`,
  `Loot::nearestOutlets`, `homeShopper`, `shelterTrust()`.
- **Decision to make:** keep stock effects at household level on the supply tick
  with a panic multiplier first, then move to individual trips once vehicles and
  travel exist. Do not model money or prices until the need is clear.
- **Measure:** hours until common items sell out; stock conservation in the
  food ledger.

### 5. Evacuation, vehicles and highways
- **Model:** a `Vehicle` entity (owner, seats, fuel, condition). Trips use the
  existing road router with `Road::speedLimitKph`; add per-segment occupancy so
  speed falls with load, jams form, and stalled or crashed vehicles block lanes.
  Fuel comes from home stock or gas stations, which can run dry. Engine noise
  feeds the existing noise grid, and zombies converge on stuck traffic. People
  can abandon a vehicle and walk. Shadow evacuees add load.
- **Hooks:** `moveToSiteByRoads`, `routeBuilding(... useRoads)`, `noiseGrid`,
  `Survivor::fuelUnits`, the driving skill, `Loot::fuelStock`.
- **Measure:** evacuation rate by day; mean trip time; deaths on the road;
  share who turned back.

### 6. Looting and defense
- **Model:** break-ins as a minority behavior that rises with unmet need, low
  trust and empty stores. Occupied homes defend and barricade. Reaching for
  another household's supplies changes trust and can start a conflict.
- **Hooks:** `Loot::barricade`, `resolveFoodDispute`, relationship trust and
  resentment, `Action::Barricade`.
- **Measure:** break-ins per day against stockout timing; conflict deaths.

### 7. Returning home and aftermath
- **Model:** people turn back when roads or refuges fail, or return for family.
  Breached refuges are remembered and avoided. What people do after a barricade
  breach and how often occupants reopen it are known weak points (the worst
  sweep seeds come from doors worn down and reopened thousands of times).
- **Hooks:** `shelter` metrics, `barricade_breached` events,
  `beginSheltering`.
- **Measure:** reopen rate per barricade; time-to-hold; deaths after breach.

## Architecture (incremental, behavior-neutral first)

This follows the existing ECS direction: keep `EntityRegistry` plus dense pools,
and add only what the subsystems above need.

1. **New entity kinds.** Add `Household`, `Vehicle` and `Group` to
   `EntityKind`, extend `ENTITY_KIND_NAME` and the name and snapshot code in
   `main.cpp`. Give `Household` an `EntityId`, registered where it is created in
   `county.cpp`. Add empty `vehicles` and `groups` pools on `World`. IDs stay
   append-only.
2. **World system list.** Replace the hard-coded supply lines in `step()` (the
   `nextTime` term and the direct `tickSupplyChain` call) with a small ordered
   list of systems, each with `nextTickSeconds` and a tick function. Supply is
   the first entry; alerts, household decisions and traffic plug in after it.
3. **Response module.** Move the evacuation trigger and completion block out of
   `step()` in `sim.cpp` into its own function. Group `crisisEvacuating`,
   `crisisEvacuationStartSeconds`, `crisisShelterUntilSeconds`,
   `evacuationSite` and the `shelter*` fields into a `Response` sub-struct on
   `Survivor`.
4. **Plan contract.** Use the persistent plan contract already called for in
   `hybrid_engine_direction.md` (owner, goal, target, preconditions, progress,
   interruption reason, retry or abandonment) for reunification, evacuation and
   shopping, so logs explain why a plan failed.
5. **Events and reporting.** New `World::EventKind` values and report lines in
   the style of `shelter:`, so each subsystem is observable from the first
   patch.
6. **Defer.** An `Inventory` sub-struct (needed for grab-and-go packing) and any
   structure-of-arrays rewrite, until profiling or a real need shows up.

Steps 1 to 3 should be a behavior-neutral patch. Acceptance: `seed_sweep.sh`
prints identical per-seed death counts before and after on the same machine
(sweeps are only comparable on one device). Any difference means behavior
changed by accident.

## Validation

- **Invariants:** food, water and fuel ledgers still close; no agent or vehicle
  teleports; every vehicle has a valid owner and position; no negative stock.
- **Behavior metrics:** the "Measure" lines above, logged per run, plus the
  distribution of first-protective-action times and the stay/go split.
- **Sanity targets (assumptions to tune, not facts):** most people act on a
  warning only after a delay; family reunification precedes departure for
  households with children; looting stays a small share of households; roads
  congest before refuges fill.
- **Regression:** compare medians over 30 or more seeds, not single seeds. One
  earlier test seed swung from 33 to 499 deaths, so individual seeds are noisy.

## Build order

0. Behavior-neutral architecture patch (architecture steps 1 to 3).
1. Fix barricade reopen and hold-time behavior, the known source of the worst
   seeds.
2. Information and alerts, then the household decision.
3. School pickup and family reunification.
4. Panic buying at household level on the supply tick.
5. Vehicles, fuel and road occupancy; then individual shopping trips.
6. Looting, defense and trust consequences.
7. Grab-and-go packing (needs the `Inventory` sub-struct), groups and pets.

Each step should land with its own report lines, events and a note here on what
was assumed.

## Open questions

- Should the alert level be a county-wide scalar or per-community, since the
  county has several communities?
- Do vehicles belong to households or to individuals, and how many does a
  household own?
- How much of panic buying should stay abstract once individual trips exist?
- What fuel supply exists at gas stations, and does it run on grid power?

## References

- Texas Tribune and Beaumont Enterprise, "The Road from Rita":
  <https://apps.texastribune.org/road-from-rita/taking-on-traffic>
- Rice University report on Rita and Ike evacuation behavior, including shadow
  evacuation:
  <https://www.eurekalert.org/news-releases/520788>
- Texas House Research Organization, "Evacuation Planning in Texas: Before and
  After Hurricane Rita": <https://hro.house.texas.gov/interim/int79-2.pdf>
- National Academies, "Emergency Alert and Warning Systems" (2018), on milling,
  reunification of intimates and protective action preparation:
  <https://www.nationalacademies.org/read/24935/chapter/3>
- Wood, Mileti et al., "Milling and Public Warnings," Environment and Behavior
  (2018): <https://researchconnect.suny.edu/en/publications/milling-and-public-warnings/>
- Dynes and Quarantelli, "The Family and Community Context of Individual
  Reactions to Disaster" (1973): family and neighbors as the main confirmation
  mechanism; family obligations over occupational ones:
  <https://udspace.udel.edu/server/api/core/bitstreams/862d7184-2207-4cd3-a50c-4196d514850a/content>
- Quarantelli, "Conventional Beliefs and Counterintuitive Realities" (2008), on
  panic and looting as disaster myths:
  <https://muse.jhu.edu/article/527617/summary>
