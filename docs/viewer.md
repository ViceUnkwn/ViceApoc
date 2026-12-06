# ViceApoc run viewer

The custom viewer is a read-only browser client for the county simulation. It
uses the simulation's entity IDs and exported state; it does not update or
influence the run. The first version is aimed at debugging and design work, not
at replacing a future game renderer.

## Start the viewer

In one WSL terminal, from the project directory:

```bash
cd /mnt/d/Coding/ViceApoc
python3 scripts/viewer_server.py
```

Open `http://localhost:8765/viewer/` in the Windows browser. The local server
only binds to loopback and reads run files from `build/logs`.

## Run a saved, viewable test

In another WSL terminal:

```bash
cd /mnt/d/Coding/ViceApoc
bash scripts/run_viewed_test.sh hospital_20k_7d 20000 7 1337 --index-cases 4
```

The helper builds the current C++ sources, runs the hospital-start scenario,
and writes one named bundle in `build/logs`:

- `.log`: the readable console report.
- `.snapshot.jsonl`: full initial state while running, then the full final
  state, including skills, traits, inventories, relationships, households,
  buildings, and stocks.
- `.timeline.jsonl`: compact per-person, per-zombie, per-site state frames and
  aggregate metrics. The viewer polls it during the run and keeps the sampled
  frames so a finished test can be scrubbed later.
- `.events.jsonl`: the event journal, flushed at reporting/frame boundaries so
  new events appear during the run.

The helper refuses to overwrite a previous test bundle. Pick a different run
name to retain each experiment. Set `VICEAPOC_THREADS=8` to override its
default OpenMP thread count; append normal simulator options after the seed,
such as `--origin street` or `--no-outbreak`.

## Frame cadence and data limits

The default timeline sample interval is five simulated minutes for runs up to
one hour, one simulated hour for runs up to fourteen days, and one simulated
day for longer runs. Set `--timeline-interval SECONDS` to choose a different
cadence. For example, add `--timeline-interval 21600` for six-hour samples on a
long run. More frequent frames increase log size and serialization work, so
use a cadence that fits the question being tested.

The viewer includes county map layers, person/zombie/site inspection, household
and directed relationship inspection, needs/inventory/skills/traits/knowledge,
resource stocks, population and outbreak trend charts, event filtering, and a
text-log tail. The map state changes at saved frame intervals; simulation
events remain timestamped between those map frames. All run artifacts remain
plain JSONL or text files under `build/logs` for later analysis or future game
tools.

The generated county is still a schematic prototype rather than surveyed GIS.
Its road layer is a connected node/segment graph with named primary and county
corridors plus town street grids. Crossings are planarized into shared junctions,
and the map validator checks geometric intersections as well as graph connectivity.
Planned commute, work, and scavenging travel follows shortest paths on this graph.
Sites export building footprints, orientation, floor count, height, and a nearest-
road segment/access point; the viewer draws footprints when zoomed in. `--map-only`
exports this static world without advancing simulation time; `--map-data FILE.jsonl`
writes a compact map-and-starting-placements file, while `--snapshot FILE.jsonl`
retains the full simulation state. The county boundary remains an equal-area square
placeholder, terrain is flat outdoors, and hospital rooms and doors are abstract.
These map records are intended to become input to a future native renderer.
