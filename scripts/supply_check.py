#!/usr/bin/env python3
"""Run zombie_sim and summarise the supply chain day by day.

  python3 scripts/supply_check.py --population 3000 --days 30 --outbreak-day 7
  python3 scripts/supply_check.py --population 3000 --days 30 --no-outbreak   # steady-state check

With --no-outbreak (or before the outbreak day) the county should show ~0 deaths
and flat food/water totals. Pass --csv FILE to save the daily table.
"""
import argparse, csv, re, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument("--population", type=int, default=3000)
ap.add_argument("--days", type=int, default=30)
ap.add_argument("--outbreak-day", type=int, default=0)
ap.add_argument("--no-outbreak", action="store_true")
ap.add_argument("--no-supply", action="store_true")
ap.add_argument("--threads", type=int, default=4)
ap.add_argument("--seed", type=int, default=1337)
ap.add_argument("--bin", default="build/zombie_sim")
ap.add_argument("--csv")
a = ap.parse_args()

cmd = [a.bin, "--population", str(a.population), "--days", str(a.days), "--threads", str(a.threads)]
if a.no_outbreak: cmd.append("--no-outbreak")
if a.outbreak_day: cmd += ["--outbreak-day", str(a.outbreak_day)]
if a.no_supply: cmd.append("--no-supply")
cmd.append(str(a.seed))
# Stream the sim's output so progress is visible while it runs.
proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True, bufsize=1)
lines = []
for line in proc.stdout:
    lines.append(line)
    m = re.match(r"\[SIM DAY (\d+) .*total wall ([\d.]+)s", line)
    if m:
        print(f"\r  sim day {m.group(1)}/{a.days}  wall {float(m.group(2)):.0f}s   ", end="", file=sys.stderr, flush=True)
proc.wait()
print(file=sys.stderr)
out = "".join(lines)

rows, day, cur = [], None, {}
for line in out.splitlines():
    m = re.match(r"\[SIM DAY (\d+) ", line)
    if m:
        if cur.get("alive") is not None: rows.append(cur)
        day, cur = int(m.group(1)), {"day": int(m.group(1))}
    m = re.match(r"PEOPLE\s+alive (\d+) / (\d+) \| deaths (\d+)", line)
    if m: cur.update(alive=int(m.group(1)), deaths=int(m.group(3)))
    m = re.match(r"FOOD\s+current: sites (\d+) .*= (\d+) \|", line)
    if m: cur["food_total"] = int(m.group(2))
    m = re.match(r"WATER\s+current: sites (\d+) .*= (\d+) \|", line)
    if m: cur["water_total"] = int(m.group(2))
    m = re.match(r"SUPPLY\s+staffing utilities (\d+)% transport (\d+)% retail (\d+)% \| grid power (\d+)% \| reservoir (\d+)/", line)
    if m: cur.update(util=int(m.group(1)), transport=int(m.group(2)), retail=int(m.group(3)), grid=int(m.group(4)), reservoir=int(m.group(5)))
if cur.get("alive") is not None: rows.append(cur)

cols = ["day", "alive", "deaths", "food_total", "water_total", "util", "transport", "retail", "grid", "reservoir"]
seen = {}
for r in rows: seen[r["day"]] = r          # keep the last snapshot per day
rows = [seen[d] for d in sorted(seen)]
print(" ".join(f"{c:>10}" for c in cols))
for r in rows: print(" ".join(f"{r.get(c, ''):>10}" for c in cols))
if a.csv:
    with open(a.csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols); w.writeheader(); [w.writerow({c: r.get(c, "") for c in cols}) for r in rows]
if not a.outbreak_day and a.no_outbreak and rows:
    ok = rows[-1].get("deaths", 1) == 0
    print("\nSTEADY STATE:", "PASS (no deaths in normal life)" if ok else f"FAIL ({rows[-1]['deaths']} deaths with no outbreak)")
    sys.exit(0 if ok else 1)
