# Normal-life supply chain

The county now runs as a flow system before the outbreak, then degrades after it.
Code: `src/sim/supply.cpp` (called every 6 sim-hours from `step()`).

## Flags
- `--outbreak-day N` run N days of normal life, then seed the index cases (same origin rules as before).
- `--no-supply` the old finite-stock model, for comparison.
- `--no-outbreak` pure normal-life run; it should show zero deaths.

## Water
- Utility workers treat water into the waterworks reservoir (3 days of demand). Output scales with attending Utilities staff and grid power.
- Town homes draw from the reservoir to a 2-day tap buffer; rural homes use private wells that need grid power.
- Grid power holds while Utilities staffing >= 40%, then decays over about a week with no operators.

## Food
- Farms ship surplus to warehouses, imports (2 meals/person/day) top warehouses up, trucks restock stores below 60% of normal stock, households shop (about 30% chance per 6h when under 3 days of food; target 7 days).
- Trucking capacity scales with attending Transportation staff and grid power (fuel).
- Imports count as production in the food ledger, so the balance line still closes.

## Staffing
"Attending" = alive, not an inpatient, crisis state below Alerted, and not symptomatic. People who shelter or flee stop supplying the chain, which is what makes it collapse.

## Behaviour fixes made along the way
- Drinking at critical dehydration outranks errands (it used to lose to farm-input trips at 0.96).
- Anyone leaving home to scavenge/explore packs water and a meal, as workers already did.
- Critical dehydration with nothing carried sends a person home to a stocked tap.

## Known limits
- Staffing is a per-occupation fraction, not per-site shifts. Tiny populations have few Utilities workers, so grid failure is abrupt.
- Shopping, deliveries and imports are abstract flows, not individual trips. No prices or money.
- Wells and treatment need grid power only; fuel and generators are not modelled.
