#!/usr/bin/env python3
"""Local, read-only bridge from ViceApoc build/logs to the browser viewer."""
from __future__ import annotations

import argparse
import json
import re
import threading
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlparse

ROOT = Path(__file__).resolve().parents[1]
LOGS = ROOT / "build" / "logs"
LOCK = threading.Lock()
RUNS: dict[str, dict] = {}
SUFFIXES = (".snapshot.jsonl", "_snapshot.jsonl", ".timeline.jsonl", "_timeline.jsonl",
            ".events.jsonl", "_events.jsonl", ".log")
SAFE_NAME = re.compile(r"^[A-Za-z0-9_.-]{1,120}$")


def run_files() -> dict[str, dict[str, Path]]:
    found: dict[str, dict[str, Path]] = {}
    if not LOGS.exists():
        return found
    for path in LOGS.iterdir():
        if not path.is_file():
            continue
        for suffix in SUFFIXES:
            if path.name.endswith(suffix):
                name = path.name[:-len(suffix)]
                found.setdefault(name, {})[suffix] = path
                break
    return found


def has_footer(path: Path | None) -> bool:
    if path is None or not path.exists():
        return False
    with path.open("rb") as f:
        size = path.stat().st_size
        f.seek(max(0, size - 4096))
        tail = f.read()
    return b'"record":"footer"' in tail


def scan_appended(path: Path, kind: str, state: dict) -> None:
    offset_key = "timeline_offset" if kind == "frames" else "events_offset"
    pending_key = "timeline_pending" if kind == "frames" else "events_pending"
    size = path.stat().st_size
    old_size = state[offset_key]
    if size < old_size:
        state[offset_key] = 0
        state[pending_key] = b""
        state[kind] = []
        if kind == "events":
            state["complete"] = False
            state["events_initialized"] = False
    if kind == "events" and not state.get("events_initialized"):
        # The viewer displays a recent-event window. Seek near the end of a
        # large saved journal instead of parsing every event on first open.
        state[offset_key] = max(0, size - 524288)
        state[pending_key] = b""
        state["events_initialized"] = True
    with path.open("rb") as f:
        f.seek(state[offset_key])
        blob = f.read()
    if not blob:
        return
    state[offset_key] += len(blob)
    pending = state[pending_key]
    combined = pending + blob
    cursor = state[offset_key] - len(combined)
    lines = combined.split(b"\n")
    state[pending_key] = lines.pop()
    for raw in lines:
        line_start = cursor
        line_length = len(raw) + 1
        cursor += line_length
        if not raw.strip():
            continue
        if kind == "frames" and raw.startswith(b'{"record":"frame"'):
            # Keep frame offsets and aggregate data only; load the large state
            # tuple arrays from disk when the user scrubs to that frame.
            try:
                sim_match = re.search(rb'"sim_seconds":([0-9]+)', raw)
                metrics_key = raw.rfind(b',"metrics":')
                metrics_end = raw.rfind(b"}}")
                metrics = json.loads(raw[metrics_key + 11:metrics_end + 1]) if metrics_key >= 0 and metrics_end > metrics_key else {}
                state["frames"].append({"offset": line_start, "length": line_length,
                                        "sim_seconds": int(sim_match.group(1)) if sim_match else 0,
                                        "metrics": metrics})
            except (ValueError, json.JSONDecodeError):
                continue
        else:
            try:
                row = json.loads(raw)
            except (UnicodeDecodeError, json.JSONDecodeError):
                continue
            if kind == "events" and row.get("record") == "event":
                state["events"].append(row)
                if len(state["events"]) > 600:
                    del state["events"][:-600]
            elif row.get("record") == "footer":
                state["complete"] = True


def refresh_run(name: str, files: dict[str, Path]) -> dict:
    state = RUNS.setdefault(name, {"frames": [], "events": [], "complete": False,
                                   "timeline_offset": 0, "timeline_pending": b"",
                                   "events_offset": 0, "events_pending": b""})
    timeline = files.get(".timeline.jsonl") or files.get("_timeline.jsonl")
    event_stream = files.get(".events.jsonl") or files.get("_events.jsonl")
    if timeline:
        scan_appended(timeline, "frames", state)
    if event_stream:
        scan_appended(event_stream, "events", state)
    snapshot = files.get(".snapshot.jsonl") or files.get("_snapshot.jsonl")
    state["snapshot_mtime"] = str(snapshot.stat().st_mtime_ns) if snapshot and snapshot.exists() else ""
    if state["complete"]:
        state["status"] = "complete"
    elif timeline:
        state["status"] = "running"
    elif event_stream:
        state["status"] = "event log"
    elif snapshot:
        state["status"] = "snapshot only"
    else:
        state["status"] = "text log only"
    state["modified_ns"] = max((p.stat().st_mtime_ns for p in files.values()), default=0)
    state["files"] = files
    return state


class Handler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(ROOT), **kwargs)

    def log_message(self, fmt, *args):
        return

    def send_json(self, value, status=200):
        data = json.dumps(value, separators=(",", ":")).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def send_bytes(self, data: bytes, content_type: str):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path == "/api/runs":
            result = []
            with LOCK:
                for name, files in run_files().items():
                    state = RUNS.get(name, {})
                    snapshot = files.get(".snapshot.jsonl") or files.get("_snapshot.jsonl")
                    timeline = files.get(".timeline.jsonl") or files.get("_timeline.jsonl")
                    event_stream = files.get(".events.jsonl") or files.get("_events.jsonl")
                    complete = state.get("complete", False) or has_footer(timeline) or has_footer(event_stream)
                    status = ("complete" if complete else
                              "running" if timeline else
                              "event log" if event_stream else
                              "snapshot only" if snapshot else "text log only")
                    result.append({"name": name, "complete": complete, "status": status,
                                   "modified_ns": max((p.stat().st_mtime_ns for p in files.values()), default=0),
                                   "frames": len(state.get("frames", [])),
                                   "latest_sim_seconds": state.get("frames", [])[-1]["sim_seconds"] if state.get("frames") else 0,
                                   "snapshot_mtime": str(snapshot.stat().st_mtime_ns) if snapshot else "",
                                   "has_snapshot": snapshot is not None,
                                   "has_timeline": timeline is not None,
                                   "has_events": event_stream is not None,
                                   "has_log": ".log" in files})
            result.sort(key=lambda x: (x["modified_ns"], x["name"]), reverse=True)
            return self.send_json(result)

        parts = parsed.path.strip("/").split("/")
        if len(parts) >= 4 and parts[:2] == ["api", "run"]:
            name = unquote(parts[2])
            if not SAFE_NAME.fullmatch(name):
                return self.send_json({"error": "invalid run name"}, 400)
            with LOCK:
                files = run_files().get(name, {})
                if not files:
                    return self.send_json({"error": "run not found"}, 404)
                state = refresh_run(name, files)
                action = parts[3]
                query = parse_qs(parsed.query)
                if action == "snapshot":
                    path = files.get(".snapshot.jsonl") or files.get("_snapshot.jsonl")
                    if not path:
                        return self.send_json({"error": "snapshot not found"}, 404)
                    return self.send_bytes(path.read_bytes(), "application/x-ndjson; charset=utf-8")
                if action == "index":
                    return self.send_json({"complete": state["complete"], "status": state["status"],
                                           "snapshot_mtime": state["snapshot_mtime"],
                                           "frames": [{"i": i, "sim_seconds": f["sim_seconds"], "metrics": f["metrics"]}
                                                      for i, f in enumerate(state["frames"])],
                                           "events": state["events"][-300:]})
                if action == "frame":
                    path = files.get(".timeline.jsonl") or files.get("_timeline.jsonl")
                    if not path:
                        return self.send_json({"error": "timeline not found"}, 404)
                    try:
                        i = int(query.get("i", ["-1"])[0])
                        frame = state["frames"][i]
                    except (ValueError, IndexError):
                        return self.send_json({"error": "frame index not found"}, 404)
                    with path.open("rb") as f:
                        f.seek(frame["offset"])
                        data = f.read(frame["length"])
                    return self.send_bytes(data, "application/x-ndjson; charset=utf-8")
                if action == "log":
                    path = files.get(".log")
                    if not path:
                        return self.send_json({"error": "log not found"}, 404)
                    return self.send_bytes(path.read_bytes()[-24000:], "text/plain; charset=utf-8")
        return super().do_GET()


def main():
    parser = argparse.ArgumentParser(description="Serve the ViceApoc viewer and read-only build/logs API")
    parser.add_argument("--host", default="127.0.0.1", help="bind address; loopback keeps the viewer local")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    LOGS.mkdir(parents=True, exist_ok=True)
    server = ThreadingHTTPServer((args.host, args.port), Handler)
    print(f"ViceApoc viewer: http://localhost:{args.port}/viewer/")
    print(f"Watching run bundles in: {LOGS}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nViewer server stopped.")
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
