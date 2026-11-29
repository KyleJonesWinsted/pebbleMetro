#!/usr/bin/env python3
"""Build src/pkjs/stops.js from Metro Transit's GTFS feed.

Usage:
    python3 tools/build_stops.py                 # download the feed and build
    python3 tools/build_stops.py --gtfs gtfs.zip # use an already-downloaded feed

Output: module.exports = {feed, routes, headsigns, stops}. feed has the schedule's start/end dates
(YYYYMMDD); the rest are one record per line, "|"-separated:
    routes:    route_id|short|label|description|color|text_color   (in display order; colors are hex)
    headsigns: direction|headsign                 (e.g. "SB|Mall of America"; referenced by index)
    stops:     stop_id|lat*1e5|lon*1e5|name|route_id.headsign_index,...
A stop lists one route_id.headsign entry per direction it's served in on that route, busiest
first; the headsign is the most common one for trips in that direction stopping there.
Route ids match NexTrip's route_id (e.g. 901 = Blue Line).
"""
import argparse
import csv
import io
import os
import sys
import tempfile
import urllib.request
import zipfile
from collections import Counter

GTFS_URL = "https://svc.metrotransit.org/mtgtfs/gtfs.zip"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "src", "pkjs", "stops.js")


def open_csv(zf, name):
    return csv.DictReader(io.TextIOWrapper(zf.open(name), encoding="utf-8-sig"))


def clean(s):
    return s.replace("|", "/").replace("\n", " ").strip()


def route_names(row):
    """(short, label): short for compact lists ("21", "Blue"), label for titles ("Route 21", "Blue Line")."""
    short = row.get("route_short_name", "").strip()
    long_name = row.get("route_long_name", "").strip()
    if short:
        return short, ("Route " + short) if short.isdigit() else short
    if long_name.startswith("METRO ") and long_name.endswith(" Line"):
        letter = long_name[len("METRO "):-len(" Line")]
        return letter, letter + " Line"
    return long_name or row["route_id"], long_name or row["route_id"]


def build(zip_path):
    zf = zipfile.ZipFile(zip_path)

    routes = {}
    for row in open_csv(zf, "routes.txt"):
        short, label = route_names(row)
        try:
            order = int(row.get("route_sort_order") or 99999)
        except ValueError:
            order = 99999
        routes[row["route_id"]] = (order, short, label, row.get("route_desc", ""),
                                   row.get("route_color", "").strip(), row.get("route_text_color", "").strip())

    trips = {}  # trip_id -> (route_id, direction_id, direction, headsign)
    for row in open_csv(zf, "trips.txt"):
        if row["route_id"] in routes:
            trips[row["trip_id"]] = (row["route_id"], row.get("direction_id", ""),
                                     clean(row.get("direction", "")), clean(row.get("trip_headsign", "")))
    # stop_id -> route_id -> direction_id -> Counter((direction, headsign))
    service = {}
    for row in open_csv(zf, "stop_times.txt"):
        t = trips.get(row["trip_id"])
        if t:
            by_dir = service.setdefault(row["stop_id"], {}).setdefault(t[0], {})
            by_dir.setdefault(t[1], Counter())[(t[2], t[3])] += 1
    routes_by_stop = {sid: set(rs) for sid, rs in service.items()}

    served = set().union(*routes_by_stop.values()) if routes_by_stop else set()
    route_order = sorted(served, key=lambda r: (routes[r][0], routes[r][1]))
    rank = {r: i for i, r in enumerate(route_order)}
    route_lines = ["|".join([r] + [clean(x) for x in routes[r][1:]]) for r in route_order]

    headsigns, headsign_index = [], {}

    def headsign_id(key):
        if key not in headsign_index:
            headsign_index[key] = len(headsigns)
            headsigns.append(key)
        return headsign_index[key]

    def route_entries(sid):
        entries = []
        for r in sorted(service[sid], key=rank.get):
            dirs = sorted(service[sid][r].values(), key=lambda c: -sum(c.values()))
            for counter in dirs:
                entries.append(f"{r}.{headsign_id(counter.most_common(1)[0][0])}")
        return ",".join(entries)

    stop_lines = []
    for row in open_csv(zf, "stops.txt"):
        if row.get("location_type", "0") not in ("", "0"):
            continue  # skip stations, entrances, etc.; NexTrip wants boarding stops
        sid = row["stop_id"]
        rs = routes_by_stop.get(sid)
        if not sid.isdigit() or not rs:
            continue  # NexTrip ids are numeric; skip stops with no scheduled service
        lat = round(float(row["stop_lat"]) * 1e5)
        lon = round(float(row["stop_lon"]) * 1e5)
        stop_lines.append((int(sid), f"{sid}|{lat}|{lon}|{clean(row['stop_name'])}|{route_entries(sid)}"))
    stop_lines.sort()

    feed = {"start": "", "end": ""}
    if "feed_info.txt" in zf.namelist():
        info = next(open_csv(zf, "feed_info.txt"), {})
        feed = {"start": info.get("feed_start_date", ""), "end": info.get("feed_end_date", "")}

    with open(OUT, "w", encoding="utf-8") as f:
        f.write("// GENERATED by tools/build_stops.py from Metro Transit GTFS. Do not edit.\n")
        f.write("// routes: route_id|short|label|description|color|text_color\n")
        f.write("// headsigns: direction|headsign\n")
        f.write("// stops:  stop_id|lat*1e5|lon*1e5|name|route_id.headsign_index,...\n")
        f.write("module.exports = {\n")
        f.write(f"  feed: {{ start: {js_string(feed['start'])}, end: {js_string(feed['end'])} }},\n")
        f.write(f"  routes: {js_string(chr(10).join(route_lines))},\n")
        f.write(f"  headsigns: {js_string(chr(10).join(d + '|' + h for d, h in headsigns))},\n")
        f.write(f"  stops: {js_string(chr(10).join(line for _, line in stop_lines))}\n")
        f.write("};\n")
    print(f"Wrote {len(route_lines)} routes, {len(headsigns)} headsigns, {len(stop_lines)} stops to {OUT} "
          f"({os.path.getsize(OUT) / 1024:.0f} KB)")


def js_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--gtfs", help="path to a downloaded gtfs.zip (default: download it)")
    args = ap.parse_args()

    if args.gtfs:
        build(args.gtfs)
        return
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "gtfs.zip")
        print(f"Downloading {GTFS_URL} ...", file=sys.stderr)
        urllib.request.urlretrieve(GTFS_URL, path)
        build(path)


if __name__ == "__main__":
    main()
