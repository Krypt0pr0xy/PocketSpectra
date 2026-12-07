#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds the offline base map (app/src/main/assets/basemap.bin) from Natural Earth GeoJSON
# (public domain, https://www.naturalearthdata.com). Europe in 1:10m, the rest of the world 1:50m.
# Usage: make_basemap.py <dir with ne_*.geojson> <out.bin>
#
# Format (big endian): "RSBM" u8 version
#   u8 layerCount, per layer: u8 id, u32 lineCount, per line: u16 n, n x (i32 lat*1e5, i32 lon*1e5)
#   u32 pointCount, per point: u8 kind (0 city, 1 airport), u8 rank (0 = most important),
#       i32 lat*1e5, i32 lon*1e5, u8 len, utf-8 name
import json
import struct
import sys

src, out = sys.argv[1], sys.argv[2]
EU = (-25.0, 30.0, 45.0, 72.0)  # lon0, lat0, lon1, lat1

# layer ids (must match OfflineBaseMap.kt)
COAST_WORLD, BORDER_WORLD, COAST_EU, BORDER_EU, STATES_EU, LAKES = 0, 1, 2, 3, 4, 5


def load(name):
    with open(f"{src}/{name}.geojson", encoding="utf-8") as f:
        return json.load(f)["features"]


def lines_of(geom):
    if not geom:
        return []
    t, c = geom["type"], geom["coordinates"]
    if t == "LineString":
        return [c]
    if t == "MultiLineString":
        return c
    if t == "Polygon":
        return c[:1]
    if t == "MultiPolygon":
        return [p[0] for p in c]
    return []


def inside(p, box):
    return box[0] <= p[0] <= box[2] and box[1] <= p[1] <= box[3]


def runs_where(line, pred):
    """Runs of consecutive points where pred holds for the point or one of its neighbours,
    so segments crossing the box edge are kept."""
    runs, cur = [], []
    n = len(line)
    for i, p in enumerate(line):
        near = pred(p) or (i > 0 and pred(line[i - 1])) or (i + 1 < n and pred(line[i + 1]))
        if near:
            cur.append(p)
        else:
            if len(cur) > 1:
                runs.append(cur)
            cur = []
    if len(cur) > 1:
        runs.append(cur)
    return runs


def clip(line, box):
    return runs_where(line, lambda p: inside(p, box))


def outside_runs(line, box):
    """Parts outside the box (world layer, so Europe is not drawn twice)."""
    return runs_where(line, lambda p: not inside(p, box))


def simplify(pts, tol):
    """Douglas-Peucker in degrees."""
    if len(pts) < 3:
        return pts
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        ax, ay = pts[a]
        bx, by = pts[b]
        dx, dy = bx - ax, by - ay
        n = (dx * dx + dy * dy) ** 0.5 or 1e-12
        best, idx = 0.0, -1
        for i in range(a + 1, b):
            px, py = pts[i]
            d = abs(dy * px - dx * py + bx * ay - by * ax) / n
            if d > best:
                best, idx = d, i
        if best > tol and idx > 0:
            keep[idx] = True
            stack += [(a, idx), (idx, b)]
    return [p for p, k in zip(pts, keep) if k]


def split_long(line, maxn=60000):
    return [line[i:i + maxn + 1] for i in range(0, len(line) - 1, maxn)]


layers = {}


def add(layer, line):
    if len(line) >= 2:
        for part in split_long(line):
            layers.setdefault(layer, []).append(part)


for f in load("ne_50m_coastline"):
    for l in lines_of(f["geometry"]):
        for r in outside_runs(l, EU):
            add(COAST_WORLD, simplify(r, 0.02))
for f in load("ne_50m_admin_0_boundary_lines_land"):
    for l in lines_of(f["geometry"]):
        for r in outside_runs(l, EU):
            add(BORDER_WORLD, simplify(r, 0.02))
for f in load("ne_10m_coastline"):
    for l in lines_of(f["geometry"]):
        for r in clip(l, EU):
            add(COAST_EU, simplify(r, 0.004))
for f in load("ne_10m_admin_0_boundary_lines_land"):
    for l in lines_of(f["geometry"]):
        for r in clip(l, EU):
            add(BORDER_EU, simplify(r, 0.003))
for f in load("ne_10m_admin_1_states_provinces_lines"):
    for l in lines_of(f["geometry"]):
        for r in clip(l, EU):
            add(STATES_EU, simplify(r, 0.006))
for f in load("ne_50m_lakes"):
    for l in lines_of(f["geometry"]):
        add(LAKES, simplify(l, 0.01))

points = []
for f in load("ne_10m_populated_places_simple"):
    p = f["properties"]
    lon, lat = f["geometry"]["coordinates"]
    pop = p.get("pop_max") or 0
    eu = inside((lon, lat), EU)
    if (eu and pop >= 40000) or pop >= 2_000_000 or p.get("adm0cap") == 1:
        rank = 0 if pop >= 1_000_000 or p.get("adm0cap") == 1 else 1 if pop >= 250_000 else 2
        points.append((0, rank, lat, lon, p.get("name") or ""))
for f in load("ne_10m_airports"):
    p = f["properties"]
    lon, lat = f["geometry"]["coordinates"]
    code = (p.get("iata_code") or "").strip()
    if not code or "military" in (p.get("type") or ""):
        continue
    if code == "TXL":  # closed 2020, replaced by BER
        code, lat, lon = "BER", 52.3667, 13.5033
    eu = inside((lon, lat), EU)
    major = "major" in (p.get("type") or "")
    if eu or major:
        points.append((1, 0 if major else 1, lat, lon, code))

with open(out, "wb") as o:
    o.write(b"RSBM" + struct.pack(">B", 1))
    o.write(struct.pack(">B", len(layers)))
    total = 0
    for lid in sorted(layers):
        ls = layers[lid]
        o.write(struct.pack(">BI", lid, len(ls)))
        for l in ls:
            o.write(struct.pack(">H", len(l)))
            for lon, lat in l:
                o.write(struct.pack(">ii", round(lat * 1e5), round(lon * 1e5)))
            total += len(l)
        print(f"layer {lid}: {len(ls)} lines, {sum(len(l) for l in ls)} points")
    o.write(struct.pack(">I", len(points)))
    for kind, rank, lat, lon, name in points:
        b = name.encode("utf-8")[:255]
        o.write(struct.pack(">BBiiB", kind, rank, round(lat * 1e5), round(lon * 1e5), len(b)) + b)
    print(f"{len(points)} places/airports, {total} line points")
