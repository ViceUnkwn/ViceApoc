# Decision architecture: how people decide, and how we check it

`docs/mass_response_direction.md` says what a county of people would do in an
outbreak. This document says how the AI should decide it, and how we tell
whether it decided realistically. The short version: more features will not
make the simulation more believable on their own. Better decisions, and being
able to see why each one was made, will.

## Where the AI is today

`scoreActions` in `src/ai/brain.cpp` scores 14 actions per person and takes the
highest each time the person wakes. That core is sound and cheap, and it stays.
The realism problems come from what has been built around it:

- **Override scores.** The file has about 48 lines that read or set action
  scores. Many are hard-coded winners: Flee is forced to 1.7 on the way to a refuge once
  the zombie is out of sight (`brain.cpp` ~371), scheduled Work is 1.22, shift
  Commute is 1.50, inpatient Rest is 0.65. Each was added to fix a specific bad
  behavior, so each interacts with the others in ways nobody can predict.
- **Noise and momentum.** A flat +0.12 bonus for the current action and a
  random term of up to plus or minus 0.04 on every score (`brain.cpp` ~400) break
  ties. They are not decisions.
- **Re-deciding constantly.** Nobody commits to anything except through those
  overrides, so people re-decide every few seconds to every hour depending on
  cadence (`survivorCadence` in `sim.cpp`). Several bugs we fixed share this
  cause: the evacuation re-trigger loop, the road router stall, and doors
  reopened thousands of times.
- **Fixed crisis thresholds.** `crisisStateFor` maps awareness to
  Routine/Concerned/Alerted/Survival at 0.12, 0.38 and 0.70 with no hysteresis,
  although the behavior contract in `hybrid_engine_direction.md` asks for it.
  Most scores still read the awareness float directly.
- **Scattered plans.** Persistent targets exist piecemeal: `foodTargetSite`,
  `waterTargetSite`, `farmInputTargetSite`, `shelterSite` and `evacuationSite`,
  each with its own ad hoc retry logic.
- **Unused context.** `World::daylight()` exists and is printed in reports, but
  `Survivor::sight()` (`14 + 22 * awareness`) and the brain ignore it.

## Design: four layers plus human factors

### 1. Reflex (keep)
The current scoring for immediate danger: flee, fight, hide. It is fast and
reacts to what is in front of a person. It keeps the right to interrupt
anything when threat is high. The aim is to stop adding overrides here, not to
remove it.

### 2. Intentions (new: persistent plans)
A plan is something a person is committed to for a while: shelter, reunify,
evacuate, shop, restock food or water, care for someone. This is the plan
contract already called for in `hybrid_engine_direction.md`.

- **Fields:** owner, kind, target (site or entity), preconditions, commitment
  (a deadline or a condition), progress measure, interrupt rules, outcome.
- **Outcome reasons:** completed, interrupted, blocked, abandoned, failed. Every
  plan ends with one, and each is counted, as food plans already are.
- **How it decides:** a plan does not replace scoring. It raises the score of
  the action that serves it, and lowers the score of actions that would break
  it. Reflex can still win when threat is high, and the plan then resumes or is
  abandoned with a recorded reason. This is what the 1.7 override is doing by
  hand today.
- **Limits:** one active plan plus at most one suspended one per person, so the
  state stays small and explainable.
- **First users:** shelter and evacuation (replacing the override and the
  `crisisEvacuating`, `evacuationSite` and `shelter*` fields, which the
  architecture steps group into a `Response` sub-struct), then food and water
  targets.

### 3. Beliefs and risk perception (extend)
People act on what they believe, not on ground truth. The code already tracks
direct evidence, rumors and per-fact confidence. What is missing is the
pipeline from information to action.

- **Protective-action pipeline:** unaware, heard, believed, confirming
  (milling), decided, preparing, acting. Each step takes time. How long a person
  mills depends on source credibility, trusted people nearby, and how much
  direct evidence they have.
- **Source types:** seen, heard from a person, official. They carry different
  confidence, and the first two already exist.
- **Replace the fixed thresholds** with states derived from the pipeline, using
  hysteresis (a higher bar to enter a state than to leave it, plus a minimum
  dwell time) so new evidence raises urgency quickly without oscillation.

### 4. Household planner (new)
One cheap decision per household, such as stay, go to a site, regroup, or
hunker down. Members adopt it unless duty, traits or a hidden wound override
them. It runs on events (the alert level changes, a member is bitten or missing,
stock runs low) and on a slow timer. It is more realistic than every person
planning alone, because families decide together, and it costs work per
household instead of per person.

### Human factors (layered in one at a time)
- **Stress** narrows options: shorter planning horizon, more weight on reflex.
- **Fatigue, hunger and lack of sleep** degrade judgment and perception.
- **Social proof:** seeing neighbors leave raises a person's own leave score,
  which is where shadow evacuation comes from.
- **Duty against family:** weighted by role, occupation and the Leadership
  skill, with family usually winning.
- **Trauma drift:** witnessed deaths slowly shift caution and trust.
- **Daylight:** sight scales with `daylight()`, and people avoid unsafe travel
  in the dark. The clock already exists.

## Make behavior observable first

Realism cannot be tuned if nobody can see why a decision was made.

### Decision trace
For a sampled set of people (for example `--trace-agent ID` or
`--trace-sample N`), write a JSONL record each time they decide: time, the top
three action scores before and after overrides, which override or plan changed
the winner, active plan and its state, belief state, and a short percept
summary. It follows the existing `--events` and `--snapshot` style, is off by
default, and answers "why did she do that."

### Override counters
Count how often each override or plan decided the winning action. This measures
how much behavior comes from hacks, and it shows which overrides are safe to
retire as the plan layer takes over. It is cheap and has no effect on behavior.

### Plan outcome counters
Per plan kind, how many started, completed, were interrupted, blocked,
abandoned or failed, with the reason. This is the explainable-failure logging
the behavior contract asks for.

## Scenario tests

Small fixed setups with an expected qualitative result, run from a flag such as
`--scenario NAME`. They check behavior, not death counts, and each runs over
several seeds with a pass threshold (for example, at least 80% of runs behave as
expected), because a single run is too noisy to trust.

A small scenario builder would place sites, households and people by hand,
reusing the site and household creation code in `county.cpp` where possible.
A script in the style of `seed_sweep.sh` would run them and print pass or fail.

| Scenario | Expected behavior |
|---|---|
| Family of four at home when the alert hits | Adults confirm with each other before anyone leaves; children are not sent out alone |
| School at 10:00 | Parents head for the school; students nobody collects shelter there instead of walking home through zombies |
| Nurse on shift | Stays on duty until staffing, orders or a family call changes the choice; the choice follows duty and family weights |
| Barricaded home, door worn down | Occupants do not reopen it repeatedly; after a breach they retreat or flee instead of standing in the doorway |
| Partner bitten and hiding it | Household response follows relationship strength and knowledge, not a fixed rule |
| Store when the alert hits (later) | Demand drains stock and shelves can empty |

The first scenarios will probably fail on today's code. That is the point: they
turn "this looks wrong" into a repeatable check before any fix.

## Calibration approach

- **Tune to stylized facts, not death counts.** The shelter patch did not move
  deaths, and that was fine. Chasing a lower number would lock in wrong
  behavior. Targets are response-delay distributions, shadow evacuation,
  reunification before leaving, family-first choices and a low looting share,
  all listed as assumptions with sources in `mass_response_direction.md`.
- **One mechanism at a time.** Change one thing, run 30 or more seeds, and
  compare against the same seeds before the change.
- **Distributions over single runs.** The outbreak is chaotic (one test seed went
  from 33 to 499 deaths), so report medians, the share of seeds that got better
  or worse, and the scenario pass rates. Sweeps are only comparable on one
  machine.
- **Review the trace.** Read a sample of decision traces after each change; the
  numbers alone do not show whether the reasons make sense.

## Performance and determinism guardrails

- Plans must not add think events. They change what a person chooses at an
  existing wake, not how often they wake.
- The household planner is event-driven, not run every step.
- Keep the parallel phases read-only. Plan and belief updates belong in the
  serial resolve phase, as action effects already do.
- Use the keyed deterministic random (`World::randomFor`) so a run stays
  reproducible.
- Tracing is off by default and limited to sampled people.

## Migration path

Each step is a patch with its own acceptance check.

1. **Trace and counters.** Decision trace, override counters and plan outcome
   counter scaffolding. No behavior change; the sweep output must be identical.
2. **Scenario flag.** The builder, the checker script and the first three
   scenarios. They record today's behavior and may fail.
3. **Hysteresis for crisis state.** Smallest behavior change that fixes a known
   gap.
4. **Plan layer.** Port shelter and evacuation first, retiring the 1.7 override,
   then food and water targets. Check with the override counters and scenarios.
5. **Household planner,** with dependents and reunification as its first
   decisions.
6. **Belief pipeline and milling delay,** with alerts and institutions.
7. **Human factors,** one at a time, each with its own scenario.

## Risks

- **Complexity.** Every layer multiplies interactions. The trace and scenarios
  come first so that added layers stay explainable.
- **Overfitting to scenarios.** Scenarios catch regressions; they do not prove
  realism. Keep them few and qualitative.
- **Speed.** Per-person logic at 50,000 agents must stay cheap, which is why the
  household planner and event-driven plans matter.
- **Losing the reflex layer.** It should stay simple and fast, because
  immediate danger needs immediate response.

## Open questions

- Should plans carry an explicit cost or utility estimate, or stay as score
  adjustments? The score approach matches the current brain and avoids a
  rewrite; utility curves or goal-oriented planning are the usual alternatives
  and can be revisited if plans prove too crude.
- How detailed should beliefs become: a few facts with confidence (as now), or
  a person's own theory of the outbreak?
- At what age do children make decisions of their own?
- Which overrides can be retired first once plans exist?

Related: `docs/mass_response_direction.md` (what to model),
`docs/hybrid_engine_direction.md` (behavior contract and plan contract),
`docs/shelter.md` (the baseline this builds on).
