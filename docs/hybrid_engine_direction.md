# Hybrid simulation engine direction

This project is building a custom simulation engine and a lightweight native
viewer on top of it. The simulation remains the source of truth; a future
viewer will read stable entity IDs, world snapshots, and an event stream. This
does not depend on a general-purpose game engine.

## Current architecture

- `World::sv`, `World::zb`, and `World::loot` are dense, append-only pools.
  Scheduled updates still operate on these existing pools so current behavior
  and cache locality are preserved while the engine evolves.
- `EntityRegistry` assigns stable IDs and maps each ID to its current entity
  kind and pool index. IDs are not recycled because entities are not removed
  from the pools. Dead agents remain addressable for history and inspection.
- Survivor relationships are sparse directed edges stored in sorted per-agent
  vectors. Each side has its own familiarity, closeness, trust, respect, fear,
  resentment, and obligation values. No all-pairs relationship matrix is used.
  New acquaintance edges from close contact receive a single journal event;
  repeated contact updates familiarity and interaction count without flooding
  the event stream with duplicates. To prevent one crowded school, hospital, or
  shelter from creating near-clique memory, each person retains at most 64
  acquaintance-only edges; pre-existing family, work, class, neighbor, and
  other established ties are not displaced by this limit. The periodic report
  now separates living outgoing edges from retained historical edges and
  summarizes tie types, trusted/strained edges, and the mean directed
  relationship values so social development can be compared across runs. The
  starting graph includes household family ties, sparse work/classmate chains,
  up to two nearby household-neighbor ties per household within 500 m, and a
  small age-adjusted sample of friendships among neighbors and coworkers.
  A seed-keyed subset of nearby households also gets one extended-family link
  per household, with stronger trust, closeness, and obligation than an ordinary
  neighbor. This creates cross-household kin support without a neighborhood
  clique; the report separates household-relative, cross-household extended
  kin, partner, parent/child, sibling, and roommate edges.
- Relationship state affects ally selection, helping, group-seeking, resource
  conflict, and reactions to a witnessed death. Contact builds familiarity;
  consequential actions change trust and closeness. Food sharing is a distinct
  action that transfers a real carried ration, favors household or trusted
  ties, and records a social event. The recipient search favors a hungry
  household member or trusted survivor, even when an unrelated passerby is
  physically closer.
- Outbreak knowledge is now individual, persistent state. Each survivor keeps
  an evidence mask, the number of new evidence classes learned, the time and
  source of their latest evidence, and an awareness score. The snapshot exports
  both a compact evidence mask and readable evidence names. Evidence separates
  seeing or hearing a zombie, seeing symptoms or a bite, being bitten,
  witnessing a death, experiencing symptoms, and hearing a rumor. New evidence
  is recorded as an event and exported with the survivor snapshot. The
  `outbreak_evidence_gained` event value is the newly learned mask, and its
  target is the person or zombie that supplied the evidence. Close contact
  passes weaker rumors weighted by trust and family ties. Crisis stages
  are exposed in snapshots and the SVG population view. Caution, courage,
  empathy, occupation duty, and security skill shape supply seeking, regrouping,
  and the choice to leave a shift. Rumors raise awareness without automatically
  forcing every worker to flee; direct evidence and essential-role duty affect
  the evacuation decision. Evacuation start and safe-home completion are both
  journaled, so a worker can reconsider a later shift.
  Social contact prefers a known friend or family member nearby over
  an unrelated nearest passerby, so relationship weights participate in rumor
  and site-knowledge sharing when people are together.
  A shift evacuation has its own event with the survivor, home destination, and
  evacuation-drive score so the timeline can explain when a worker abandons
  their ordinary schedule.
- Each survivor now separates firsthand outbreak facts from hearsay: seeing a
  zombie, inferring bite transmission after a witnessed bite followed by
  symptoms or reanimation, and witnessing reanimation are distinct facts. A
  symptomatic person can also infer the connection from their own bite. The
  turning timer preserves the deceased person's stable identity so witnesses
  can connect the bite and reanimation. Bite witnesses keep a four-entry,
  expiring episodic memory. Rumors carry the informant and move
  over existing relationship edges; trust, respect, familiarity, negotiation,
  fear, and resentment shape whether the receiver accepts them. When a rumor is
  later confirmed firsthand, that survivor's trust and respect for the informant
  rise slightly. Direct and rumored fact counts and individual masks are
  available in the report and snapshot. Each fact also has per-person
  confidence: direct evidence sets certainty to 1, while hearsay acceptance is
  weighted by sender confidence and relationship credibility, then decays at
  each relay. A rumor remembers its first messenger and witness lineage; up to
  two different firsthand lineages can independently corroborate it. Hearing
  the same story relayed through another person does not count as new evidence.
  Corroboration raises confidence with diminishing returns, modestly improves
  the receiver's trust and respect for that messenger, and raises crisis
  awareness. Rumor, corroboration, direct-learning, and confirmation events
  identify the fact in `detail`; `value` is confidence. Snapshots retain direct
  sources, first messengers, lineages, corroborators, and unresolved rumor
  confidence. Unarmed
  survivors' willingness to fistfight and their exposure risk when helping an
  injured person now scale with confidence; empathy,
  household ties, and medical skill temper that response.
- Occupations now affect daily behavior through a scheduled `Work` action.
  Farm workers produce food from on-site work time, skills, tools, livestock,
  and finite seed/feed inventories. Farm workers are assigned by proximity to
  reduce unrealistic cross-county commutes. When the reserve runs low, assigned
  farm workers can travel to a known supplier, carry inputs back, and restore
  farm production. As outbreak awareness grows, available farm labor receives
  a skill-, empathy-, and courage-weighted reason to keep producing food when
  local danger is low. Shift travel has stronger routine priority, and active
  farm workers can eat and drink from finite workplace stocks without leaving
  their duties. Hospital and clinic workers can spend finite medical stock to
  treat a nearby patient. Work hours are counted by occupation and site. The
  recent no-outbreak 30-day run still had 728 dehydration deaths and only
  511,657 farm meals produced, so this is an improved baseline, not a finished
  food economy.
- The county site catalog includes pharmacies, motels, auto repair, gun shops,
  lumberyards, farm supply, veterinary clinics, banks, food processors, and
  food warehouses. Food portions are kept separate from general factory and
  warehouse goods. Local service knowledge includes nearby food, medical,
  tool, and weapon locations.
- Personal firearms and ammunition are represented on survivors. Police and
  rare prepper households can start with equipment; finite police and gun shop
  stocks can be scavenged. Shots consume ammunition, use Security and
  Awareness skills, and create noise events that zombies can hear.
- Potable water is a finite stock at households and selected sites, with a
  small carried quantity for workers and commuters. Thirst and hydration
  reserves drive drinking and water scavenging; water use, transfer, source,
  and dehydration deaths are reported and exported in snapshots. If hydration
  reserve falls below about three and a half days, a thirsty person carrying
  water prioritizes drinking over ordinary non-combat work unless a zombie is
  within immediate reach. Residents know several nearby public water locations;
  if those sources are dry, severe thirst raises exploration and widens local
  site discovery. Household locations remain private and stored water finite.
  County spring/well sites recharge daily into capped local buffers; the current
  generator targets 1.1 times modeled baseline demand and is a tunable
  hydrology placeholder, not a measured county yield. Water quality, drought,
  power, and municipal delivery remain unmodeled.
- The world retains a bounded 32,768-event journal for quick in-memory
  inspection. Optional `--events FILE.jsonl` writes a schema-4 streaming
  journal with entity ID mappings, all events as they happen, and a final
  footer. The file preserves the full run history even when the in-memory
  ring overwrites older entries. Newly reanimated zombies are added to the
  entity map before their events are written. Setup-time events, including
  seeded index cases, are copied into the stream before the first sim step.
- `--snapshot FILE.jsonl` exports a schema-6 full-state snapshot: road nodes
  and named road segments, site-to-road access points, communities, building
  footprints, sites, households, survivors, zombies, and directed relationship
  edges. Survivor records include
  crisis state, awareness, evidence mask, and
  latest evidence source/time, plus direct/rumored outbreak facts and each
  fact's confidence. The runner writes an initial state before the first step
  and replaces it with the final state when the run ends.
- `--timeline FILE.jsonl` writes compact sampled frames of every person,
  zombie, and site plus aggregate needs, outbreak, resource, AI-update, and
  relationship metrics. The default cadence is 5 minutes for runs up to an
  hour, hourly through 14 days, then daily. `--timeline-interval SECONDS`
  overrides it. Frames are append-only, so a completed test can be scrubbed.
- `viewer/index.html` and `scripts/viewer_server.py` provide a read-only local
  browser map with run discovery, time scrubbing, individual/site inspection,
  event filtering, trend charts, and the console log tail. `scripts/run_viewed_test.sh`
  builds the current source and saves a named bundle under `build/logs`.
  Visualization never feeds decisions back into the simulation.
- Households now retain a head member and member roles. Initial sparse ties can
  be typed as partners, parents, children, siblings, relatives, or roommates,
  based on the members' generated ages.
- Ground-zero selection is keyed to the scenario and world seed: the first case
  is sampled from eligible residents and additional hospital cases are sampled
  across assigned inpatients rather than selected by pool order.

This is a hybrid identity and data-pool foundation, not yet a general-purpose
ECS. Systems still read the existing domain structs. The append-only registry
also means deletion, ID reuse, save/load, and component migration are not yet
implemented.

## Normal life to crisis: behavior contract

The simulation must start as ordinary county life and change as each person
learns what is happening. The current code has a `CrisisState` enum, individual
evidence, direct outbreak facts, rumors, and traits, but the state itself is
currently assigned from an awareness threshold. Many action scores still read
the awareness float directly. That gives us useful telemetry, but it is not yet
a complete state-driven survival policy.

| State | Intended behavior |
|---|---|
| Routine | Follow work, school, household, food, rest, and relationship routines. Notice unusual events without assuming an apocalypse. |
| Concerned | Check family and trusted people, verify rumors, preserve practical supplies, and avoid uncertain hotspots while keeping routine life when safe. |
| Alerted | Let household danger and credible evidence interrupt ordinary schedules; reunite, warn, secure essentials, and leave threatened workplaces or buildings when traits and duties allow. |
| Survival | Prioritize immediate danger, shelter, care, food and water, group safety, and defense. Courage, caution, skills, injuries, trust, obligations, and family ties shape the response. |

These states are policies, not four fixed scripts. Direct evidence should carry
more weight than rumor; a highly cautious person may prepare early, while a
skeptical person may keep working until danger is close. Transitions need
hysteresis so new evidence can raise urgency quickly without state oscillation.
The outbreak should change ordinary schedules through visible causes and
individual decisions, not by switching the whole county to one global mode.

Each durable intention should become a persistent plan with an owner, goal,
target, preconditions, expected benefit, progress, interruption reason, and
retry or abandonment rule. Existing food, water, farm-input, work, and
evacuation targets are useful starting points; consolidating them incrementally
will make logs explain why a person chose an action and why a plan failed.

### ECS direction

Keep `EntityRegistry` plus dense value pools as the current hybrid. It already
provides stable identity, contiguous iteration, and sparse relationships, and a
full ECS rewrite would not fix missing response policies or resource plans.
Evolve component storage when profiling shows a real benefit: first separate
hot movement, needs, infection, and schedule data from cold biography and
relationship history, then add system-level iteration and deterministic job
boundaries. Keep entity IDs and snapshot/event contracts stable so the future
viewer can consume the same state. This is an incremental route toward
data-oriented ECS behavior without making the renderer or a third-party game
engine the simulation authority. The specific incremental steps for the
mass-response work (new entity kinds, a world-system list, a `Response`
sub-struct) are listed in `docs/mass_response_direction.md`.

## Build the next layers in this order

1. **Stabilize ordinary life.** Close the remaining hunger and hydration gaps,
   make work attendance and local supply access observable, and rerun the
   30-day baseline before the 100-day case. A positive county stock total is
   not enough if an individual cannot reach or use it.
2. **Implement state-driven crisis response.** Turn Routine, Concerned, Alerted,
   and Survival into explicit behavior policies. Preserve the difference
   between witnessed facts and rumor, use personality and relationships to
   shape response, and record why ordinary work or household plans are
   interrupted.
3. **Make plans explainable and persistent.** Migrate food, water, commute,
   family regrouping, and evacuation to one plan contract with target,
   preconditions, progress, interruption, and failure reason. Use those reason
   counters to prevent repeated unproductive decisions.
4. **Calibrate outbreak spread and combat.** Test hospital, home, workplace,
   and street origins at 1, 4, and 8 cases. Measure first reanimation, first
   100/1,000 infections, bite targets, repeated bites, pile-ons, and survival
   decisions before tuning incubation or attack coordination.
5. **Deepen households and relationships.** Add family memory, shared plans,
   resource sharing beyond food, group roles, leadership, trust-based decisions,
   conflicts, and family separation/reunion events. Keep the social graph sparse.
6. **Complete work and survival chains.** Extend finite seed/feed with crop
   stages, seasons, work quality, livestock health and husbandry, water
   treatment and delivery, power, generators, spoilage, and repair. Tie each
   action to measurable resource changes.
7. **Improve world geography and the viewer together.** Import county outline,
   settlement density, roads, streams, land use, and building/business totals
   from public datasets. Movement should gradually use road and local building
   graphs. Extend sampled frames with carefully chosen diagnostics while keeping
   the viewer a separate read-only consumer.
8. **Refactor hot component storage only with evidence.** Profile the measured
   implementation first, then separate hot components or add deterministic
   parallel system jobs where they remove demonstrated costs.

## Reference patterns

- [Cataclysm: DDA activity handlers](https://github.com/CleverRaven/Cataclysm-DDA/blob/master/src/activity_handlers.h#L685)
  are useful for explicit task preconditions and failure causes: location,
  skill, tools/components, blocking conditions, and work already completed.
  We should carry those ideas into our task system without copying CDDA's
  character or world model.
- [Cataclysm: DDA NPC documentation](https://github.com/CleverRaven/Cataclysm-DDA/blob/master/doc/JSON/NPCs.md)
  and [NPC traits/opinions in `npc.h`](https://github.com/CleverRaven/Cataclysm-DDA/blob/master/src/npc.h)
  are useful references for keeping personality, survival needs, and opinions
  of specific people as distinct inputs. ViceApoc now keeps outbreak evidence
  separate from trust/fear/resentment on each relationship edge, so a survivor
  can know there is danger while still trusting a particular relative, or hear
  a rumor without treating it as a witnessed fact.
- [Project Zomboid agriculture](https://pzwiki.net/wiki/Agriculture) is a
  gameplay reference for making crops depend on calendar, water, health, and
  labor over days rather than granting immediate renewable food. Its sound
  attraction loop is also a useful reference for connecting gunshots,
  generators, alarms, and hordes.
- [RimWorld needs](https://rimworldwiki.com/wiki/Needs) and
  [work schedules](https://rimworldwiki.com/wiki/Basics#Schedule) are useful
  references for letting needs interrupt work and for using a character's
  traits, skills, environment, and social history to create ongoing stories.

The design combines these patterns with this project's strengths: seconds as
the simulation clock, event-driven multi-rate updates, sparse relationships,
stable entity IDs, local spatial queries, and a headless replayable world.

## Current data and behavior limits

The current map is a procedural county-scale canvas with sites and schematic
connectors, not a surveyed road/building dataset. Buildings remain coarse site
and floor abstractions. The equipment model has generic ammunition, no weapon
durability, and no line-of-sight checks for gunfire. Farm work consumes finite
seed or poultry-feed stocks, and workers can haul inputs from finite suppliers;
the current ratios and starting stocks are scenario assumptions. It does not
yet model crop stages, seasons, soil, animal health, feed use outside staffed
production, or spoilage. Water/thirst now has finite initial inventories,
personal thirst and hydration reserve, drinking and scavenging actions, and
accounting; it has no live production, treatment, or distribution.
Most occupations log work hours but do not yet provide services or produce
goods. Generators and power outages, material-based construction, corpse
looting, save/load, and periodic viewer snapshots remain future layers. These
limits mark the next implementation work rather than claims that the world is
already complete.

The crisis evidence model records personal cues and immediate relationship
rumors, but does not yet simulate radio, phone, television, dispatch, public
warnings, deliberate misinformation, or a survivor's evolving theory of how
reanimation works. The current scalar awareness is a behavioral urgency signal;
the evidence mask supplies provenance but does not yet form a full belief
system. These are the next layers for turning the first outbreak day into a
traceable shift from uncertainty to shared survival knowledge.
