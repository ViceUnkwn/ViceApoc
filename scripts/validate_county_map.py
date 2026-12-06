#!/usr/bin/env python3
"""Validate the static county geometry exported by zombie_sim --map-only."""
from __future__ import annotations

import json
import math
import sys
from collections import deque
from pathlib import Path


def load_snapshot(path: Path) -> tuple[dict, list[dict]]:
    records = []
    with path.open("r", encoding="utf-8") as source:
        for line_number, line in enumerate(source, 1):
            if not line.strip():
                continue
            try:
                records.append(json.loads(line))
            except json.JSONDecodeError as exc:
                raise ValueError(f"invalid JSON on line {line_number}: {exc}") from exc
    header = next((r for r in records if r.get("record") == "header"), None)
    if header is None:
        raise ValueError("snapshot has no header record")
    return header, records


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {Path(sys.argv[0]).name} SNAPSHOT.jsonl", file=sys.stderr)
        return 2
    path = Path(sys.argv[1])
    try:
        header, records = load_snapshot(path)
    except (OSError, ValueError) as exc:
        print(f"Map validation failed: {exc}", file=sys.stderr)
        return 1

    nodes = {int(r["id"]): r for r in records if r.get("record") == "road_node"}
    roads = [r for r in records if r.get("record") == "road"]
    sites = [r for r in records if r.get("record") == "site"]
    communities = [r for r in records if r.get("record") == "community"]
    households = [r for r in records if r.get("record") == "household"]
    people = [r for r in records if r.get("record") == "survivor"]
    zombies = [r for r in records if r.get("record") == "zombie"]
    issues: list[str] = []
    if not roads or not nodes:
        issues.append("road graph is empty")
    if int(header.get("road_nodes", -1)) != len(nodes):
        issues.append("header road-node count does not match records")
    if int(header.get("road_segments", -1)) != len(roads):
        issues.append("header road-segment count does not match records")
    for key, actual in (("communities", len(communities)), ("sites", len(sites)),
                        ("households", len(households)),
                        ("people", len(people)), ("survivors", len(people)),
                        ("zombies", len(zombies))):
        if key in header and int(header[key]) != actual:
            issues.append(f"header {key} count does not match records")

    degree = {node_id: 0 for node_id in nodes}
    adjacency = {node_id: set() for node_id in nodes}
    road_ids: set[int] = set()
    roads_by_id: dict[int, dict] = {}
    for road in roads:
        road_id = int(road["id"])
        a, b = int(road["node_a"]), int(road["node_b"])
        if road_id in road_ids:
            issues.append(f"duplicate road id {road_id}")
        road_ids.add(road_id)
        roads_by_id[road_id] = road
        if a not in nodes or b not in nodes:
            issues.append(f"road {road_id} references a missing node")
            continue
        if a == b:
            issues.append(f"road {road_id} is a self-loop")
        for node_id in (a, b):
            degree[node_id] += 1
        adjacency[a].add(b)
        adjacency[b].add(a)
        for suffix, node_id in (("a", a), ("b", b)):
            node = nodes[node_id]
            nx, ny, nz = float(node["x"]), float(node["y"]), float(node.get("z", 0))
            ex, ey, ez = (float(road[f"{suffix}{axis}"]) for axis in ("x", "y", "z"))
            if math.dist((nx, ny, nz), (ex, ey, ez)) > 0.02:
                issues.append(f"road {road_id} endpoint {suffix} disagrees with node {node_id}")
        width = float(road.get("width_m", 0))
        if not math.isfinite(width) or width <= 0:
            issues.append(f"road {road_id} has invalid width")

    # A rendered crossing should also be a graph junction. Check every
    # intersecting pair at the same elevation; grade-separated crossings are
    # allowed and remain disconnected in the graph.
    planar_crossings = 0
    for i, road_a in enumerate(roads):
        ax, ay = float(road_a["ax"]), float(road_a["ay"])
        arx, ary = float(road_a["bx"]) - ax, float(road_a["by"]) - ay
        a_len2 = arx * arx + ary * ary
        if a_len2 <= 1e-8:
            continue
        for road_b in roads[i + 1:]:
            bx, by = float(road_b["ax"]), float(road_b["ay"])
            brx, bry = float(road_b["bx"]) - bx, float(road_b["by"]) - by
            b_len2 = brx * brx + bry * bry
            if b_len2 <= 1e-8:
                continue
            if (max(ax, ax + arx) + .02 < min(bx, bx + brx) or
                    max(bx, bx + brx) + .02 < min(ax, ax + arx) or
                    max(ay, ay + ary) + .02 < min(by, by + bry) or
                    max(by, by + bry) + .02 < min(ay, ay + ary)):
                continue
            denominator = arx * bry - ary * brx
            scale = math.sqrt(a_len2 * b_len2)
            if abs(denominator) <= max(1e-8, scale * 1e-10):
                continue  # parallel or collinear; overlapping duplicates are handled separately later
            qx, qy = bx - ax, by - ay
            t = (qx * bry - qy * brx) / denominator
            u = (qx * ary - qy * arx) / denominator
            if not (-1e-8 <= t <= 1 + 1e-8 and -1e-8 <= u <= 1 + 1e-8):
                continue
            za = float(road_a.get("az", 0)) + t * (float(road_a.get("bz", 0)) - float(road_a.get("az", 0)))
            zb = float(road_b.get("az", 0)) + u * (float(road_b.get("bz", 0)) - float(road_b.get("az", 0)))
            if abs(za - zb) > .02:
                continue
            planar_crossings += 1
            ix, iy = ax + t * arx, ay + t * ary
            endpoints_a = ((math.hypot(ix - ax, iy - ay), int(road_a["node_a"])),
                           (math.hypot(ix - (ax + arx), iy - (ay + ary)), int(road_a["node_b"])))
            endpoints_b = ((math.hypot(ix - bx, iy - by), int(road_b["node_a"])),
                           (math.hypot(ix - (bx + brx), iy - (by + bry)), int(road_b["node_b"])))
            distance_a, node_a = min(endpoints_a)
            distance_b, node_b = min(endpoints_b)
            if distance_a > .02 or distance_b > .02:
                if len(issues) < 50:
                    issues.append(f"roads {road_a['id']} and {road_b['id']} cross without a junction node")
            elif node_a != node_b and len(issues) < 50:
                issues.append(f"roads {road_a['id']} and {road_b['id']} meet at different node IDs")

    degree_mismatches = [node_id for node_id, node in nodes.items()
                         if int(node.get("degree", -1)) != degree[node_id]]
    if degree_mismatches:
        issues.append(f"{len(degree_mismatches)} stored road-node degrees are incorrect")

    components = 0
    unseen = set(nodes)
    while unseen:
        components += 1
        queue = deque([unseen.pop()])
        while queue:
            current = queue.popleft()
            neighbors = adjacency[current] & unseen
            unseen.difference_update(neighbors)
            queue.extend(neighbors)
    if components > 1:
        issues.append(f"road graph has {components} disconnected components")

    width_m = float(header.get("world_width_m", 0))
    height_m = float(header.get("world_height_m", 0))
    footprint_sites = 0
    access_distances: list[float] = []
    site_ids = {int(site["id"]) for site in sites}
    for site in sites:
        x, y = float(site["x"]), float(site["y"])
        if not (0 <= x <= width_m and 0 <= y <= height_m):
            issues.append(f"site {site.get('id')} is outside the map extent")
        fw = float(site.get("footprint_width_m", 0))
        fd = float(site.get("footprint_depth_m", 0))
        rotation = float(site.get("rotation_deg", 0))
        if not all(math.isfinite(v) for v in (fw, fd, rotation)) or fw < 0 or fd < 0:
            issues.append(f"site {site.get('id')} has invalid footprint geometry")
        if fw > 0 and fd > 0:
            footprint_sites += 1
        segment_id = int(site.get("road_access_segment_id", -1))
        if segment_id not in roads_by_id:
            issues.append(f"site {site.get('id')} has no road access segment")
            continue
        ax, ay = float(site.get("entrance_x", x)), float(site.get("entrance_y", y))
        rx, ry = float(site["road_access_x"]), float(site["road_access_y"])
        distance = float(site.get("road_access_distance_m", -1))
        if not math.isfinite(distance) or distance < 0 or abs(math.hypot(ax - rx, ay - ry) - distance) > .02:
            issues.append(f"site {site.get('id')} has inconsistent road-access distance")
        road = roads_by_id[segment_id]
        dx, dy = float(road["bx"]) - float(road["ax"]), float(road["by"]) - float(road["ay"])
        length2 = dx * dx + dy * dy
        t = ((rx - float(road["ax"])) * dx + (ry - float(road["ay"])) * dy) / length2
        projected_x, projected_y = float(road["ax"]) + t * dx, float(road["ay"]) + t * dy
        if t < -.0001 or t > 1.0001 or math.hypot(projected_x - rx, projected_y - ry) > .02:
            issues.append(f"site {site.get('id')} road-access point is off its assigned segment")
        access_distances.append(distance)

    for person in people:
        for field in ("home_site", "work_site", "building"):
            site_id = int(person.get(field, 0))
            if site_id and site_id not in site_ids:
                issues.append(f"person {person.get('id')} references missing {field} site {site_id}")
    for household in households:
        site_id = int(household.get("site", 0))
        if site_id and site_id not in site_ids:
            issues.append(f"household {household.get('id')} references missing home site {site_id}")

    print(f"Map source: {header.get('map_source', 'unknown')} ({header.get('coordinate_system', 'unknown')})")
    print(f"World: {width_m:.0f} x {height_m:.0f} m; {len(communities)} communities; {len(sites)} sites")
    junctions = sum(1 for value in degree.values() if value >= 3)
    print(f"Road graph: {len(nodes)} nodes, {len(roads)} segments, {components} connected component(s), {junctions} junctions")
    print(f"Same-level road crossings checked: {planar_crossings}")
    print(f"Building footprints: {footprint_sites}/{len(sites)} sites")
    if access_distances:
        print(f"Road access: {len(access_distances)}/{len(sites)} sites; mean {sum(access_distances) / len(access_distances):.0f} m, max {max(access_distances):.0f} m")
    print(f"Starting population: {len(people)} people, {len(zombies)} zombies, {len(households)} households")
    if issues:
        print("Map validation: FAIL")
        for issue in issues:
            print(f"- {issue}")
        return 1
    print("Map validation: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
