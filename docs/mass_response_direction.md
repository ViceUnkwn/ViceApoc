# Mass-response direction: from shelter-in-place to a whole county reacting

Shelter-seeking flee, barricades and the road-router fix (`docs/shelter.md`) are
the baseline. This document says where that grows: how a county of ordinary
people finds out, decides, shops, travels, loots, regroups and comes home, and
how we build it without a rewrite. It extends the behavior contract and build
order in `docs/hybrid_engine_direction.md`; it does not replace them. How the
AI should decide all of this, and how we check that it does so realistically,
is in `docs/decision_architecture.md`.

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
7. **Nobody leaves the dependent behind by default.** Children, the elderly and
   the injured move slower, cannot decide alone, and pull the adults around them
   toward staying or fetching them. Family obligation, not an escape optimum,
   decides who is waited for.
8. **Love and risk collide.** When a relative is bitten, people hide it, care
   for it, and delay or refuse to act on what they suspect. Spread inside
   households is a main route, and the response should come from relationship
   strength, knowledge and traits, not from a fixed rule.

## The timeline we are modeling

| Stage | What people do | Main gap in the code today |
|---|---|---|
| Something is off | Check phones and news, call family, top up fuel and groceries | Awareness only spreads by contact, witnessing and personal evidence. No broadcast, phone or media channel |
| Believing it | Confirm with others, panic-buy, withdraw cash, try to reach loved ones | Shopping is an abstract per-household roll every 6 hours. No individual trips, queues or stockouts from demand |
| Stay or go | Household decision. Prepared and rural households tend to stay; households with somewhere to go leave | No household decision. Evacuation fires only for workers on shift who are away from home, and only toward home |
| Going | Load up, join the roads, jams form, fuel runs out, some turn back | No vehicle entity. `Survivor::fuelUnits` and the driving skill exist but are unused for travel |
| Breakdown | Shelves empty, some break in, others defend what they have | Scavenging exists. No theft, defense of a stash or loss of trust in neighbors |
| Regrouping | Return home, collect children and relatives at school, search for loved ones | `Survivor::evacuationSite` exists but nothing sets it. Students walk home alone |

## Current status (cross-reference with the code)

Checked by reading the code as of commit `89ab746` (later commits are docs only).
File references are approximate line numbers and will drift.

**Already in place**
- **Information:** evidence, rumors and trust-weighted gossip in `share()`
  (`sim.cpp`), with inference that bites spread (`perception.cpp`).
- **Households:** composed families with roles and a sparse relationship graph.
  About 2% are preppers with roughly 180 to 1,080 meals against 12 to 67 for the
  rest (`county.cpp` ~740).
- **Concealment and care:** `hidingWound` is set on about half of bites
  (`actions.cpp` ~1358), cleared by treatment or symptoms, and respected by
  perception (`perception.cpp` ~149). `HelpAlly` (`brain.cpp` ~190) uses medical
  items and the Medical skill, can extend incubation, and weighs the risk of
  helping someone bitten by caution, relationship and knowledge.
- **Scarcity conflict:** `resolveFoodDispute` (`actions.cpp` ~355) lowers trust
  and raises stress and resentment at low-stock sites.
- **Arms:** occupation-based starting weapons (`county.cpp` ~1557 to 1594),
  weapons and ammo scavenged from police and gun stores (`actions.cpp` ~850 to
  880), melee durability, and fight credibility in the score.
- **Supply and shelter:** the water and food chain with staffing-driven collapse
  (`supply.cpp`), shelter-seeking flee, barricades and holding (`shelter.cpp`).
- **Hospitals:** inpatients with beds and staff (`brain.cpp` ~383), trusted as a
  refuge, but see below.

**Partial**
- **Evacuation:** only workers on shift, and only toward home.
- **Shopping:** an abstract per-household roll every 6 hours, with no panic.
- **Fuel:** gas stations hold stock (`Loot::fuelStock`) and `Survivor::fuelUnits`
  exists, but nothing consumes fuel.
- **Hospitals:** no occupancy limit or triage, and they cannot be barricaded.
- **Groups:** `JoinGroup` is proximity and friend based. There are no leaders
  even though a Leadership skill exists.
- **Age:** it only gates shopping at 18 and over (`supply.cpp`), scales a few
  skills, and assigns school or retirement. Children and the elderly move,
  decide and flee exactly like adults, and nobody is a dependent. Household
  generation already pairs children with an adult (a `guardian` choice in
  `county.cpp` ~911), which can seed dependent links.

**Missing**
- **Institutions:** police, fire and government are only buildings, weapon
  stocks and shelter scores. Searching for dispatch, officials, phones, radio,
  curfew or military found nothing.
- **Vehicles and traffic.**
- **Looting, theft and defending a stash.**
- **Household decisions and reunification.**
- **Infected relatives:** no confinement, isolation, mercy or abandonment logic.
- **Bodies:** no burial or corpse handling beyond reanimation.
- **Sleep and night:** `Rest` only lowers fatigue. A daylight clock exists
  (`World::daylight()` and `daylightAt` in `types.h`) and is printed in reports,
  but `Survivor::sight()` and the brain ignore it, so there is no sleep or
  darkness behavior.
- **Community life:** churches are only a shelter score. No gatherings, vigils
  or organized help.

## Subsystems

Each subsystem lists its model, the existing hooks it uses, and what to measure.
Subsystems 8 to 11 were added after cross-referencing the code; the numbering
follows when they were added, and the build order below gives the sequence.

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

### 8. Dependents and vulnerable people
- **Model:** age and health affect speed, stamina and decision-making. Young
  children cannot choose a refuge or travel alone; a guardian link (seeded from
  household generation) makes the adult weigh the child in every evacuation,
  pickup and shelter choice. The elderly and injured move slower and may refuse
  or be unable to travel. Carrying or waiting for a dependent costs speed and
  risk, and leaving one behind has relationship and morale consequences.
- **Hooks:** `Survivor::age`, `Survivor::speed()`, `Household`, the guardian
  choice in `county.cpp`, `evacuationSite`, `Relationship*` flags.
- **Measure:** share of children with a guardian nearby at first alert; deaths
  by age band; households that split up.

### 9. Infected relatives and care
- **Model:** a bitten person may hide it (exists), and household members decide
  what to do once they suspect or see it: keep caring, confine the person to a
  room, leave, or in the worst case act against them. Choices come from
  relationship strength, knowledge of how bites spread, caution, empathy and
  medical skill. Caring keeps the bitten person among others, which is how
  spread inside a home happens. Confinement and a sealed door interact with
  barricades.
- **Hooks:** `hidingWound`, `HelpAlly`, `Loot::barricade`, bonds and trust,
  `OutbreakFact::BiteTransmission`.
- **Measure:** household secondary infections; share of bitten people hidden,
  confined or abandoned; time from bite to household response.

### 10. Institutions as actors
- **Model:** police, fire, hospital and government staff are actors, not just
  buildings. They respond or fail as staffing falls, issue or withhold alerts,
  run refuges, and are the first to lose people. Hospitals get an occupancy
  limit and triage so they can fill and turn people away. Official orders can be
  late, wrong or absent, and their credibility shapes milling and compliance.
- **Hooks:** `SiteType::Police`, `Fire`, `Government`, `Hospital`,
  `Loot::employees`, `tickSupplyChain` staffing counters, `shelterTrust()`.
- **Measure:** time to first official alert; institution staffing by day;
  hospital occupancy and turn-aways.

### 11. Daily life under stress
- **Model:** a sleep and night model (people avoid unsafe travel in the dark and
  tire without rest), handling of the dead (burial or leaving bodies, which
  matters for reanimation and for morale), and community life such as churches
  and neighbor gatherings that organize help and pass information.
- **Hooks:** `Needs::fatigue`, `Action::Rest`, `World::hourOfDay()`,
  `SiteType::Church`, `Turning` (reanimation queue).
- **Measure:** hours slept per person; unburied bodies near homes; help given
  through community channels.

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
- **New subsystems:** deaths by age band, household secondary infections,
  hospital occupancy, and time to first official alert are logged per run.
- **Sanity targets (assumptions to tune, not facts):** most people act on a
  warning only after a delay; family reunification precedes departure for
  households with children; looting stays a small share of households; roads
  congest before refuges fill.
- **Regression:** compare medians over 30 or more seeds, not single seeds. One
  earlier test seed swung from 33 to 499 deaths, so individual seeds are noisy.

## Build order

0. Behavior-neutral architecture patch (architecture steps 1 to 3).
1. Decision trace, override counters and the scenario flag, with no behavior
   change (see `docs/decision_architecture.md`).
2. Fix barricade reopen and hold-time behavior, the known source of the worst
   seeds, with a scenario that checks it.
3. Plan layer (shelter and evacuation first) and hysteresis for crisis state.
4. Dependents and vulnerable people, then the household planner and
   reunification (school pickup, family regrouping).
5. Infected relatives and care.
6. Information and alerts together with institutions as actors, including
   hospital occupancy, using the belief pipeline and milling delay.
7. Panic buying at household level on the supply tick.
8. Vehicles, fuel and road occupancy; then individual shopping trips.
9. Looting, defense and trust consequences.
10. Daily life (sleep, darkness, bodies, community), grab-and-go packing (needs
    the `Inventory` sub-struct), groups and pets.

Each step should land with its own report lines, events, scenarios and a note
here on what was assumed.

## Open questions

- Should the alert level be a county-wide scalar or per-community, since the
  county has several communities?
- Do vehicles belong to households or to individuals, and how many does a
  household own?
- How much of panic buying should stay abstract once individual trips exist?
- What fuel supply exists at gas stations, and does it run on grid power?
- How should infected-relative handling be tuned so it follows relationships and
  knowledge instead of a fixed rule, and how dark should the worst outcomes get?
- Do children make any decisions of their own, and at what age?
- How much of institutional behavior should be scripted versus emerge from
  staffing and trust?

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
