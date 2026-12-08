#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds app/src/main/assets/airlines.tsv (ICAO code -> airline name, country) from the OpenFlights
# airline table (ODbL, https://openflights.org/data). Used offline to name the airline of a callsign.
# Usage: make_airlines.py <airlines.dat> <out.tsv>
import csv
import sys

best = {}
with open(sys.argv[1], encoding="utf-8", errors="replace") as f:
    for row in csv.reader(f):
        if len(row) < 8:
            continue
        _, name, _, _, icao, _, country, active = row[:8]
        icao = icao.strip().upper()
        if len(icao) != 3 or not icao.isalpha() or name in ("", "\\N"):
            continue
        score = 1 if active == "Y" else 0
        if icao not in best or score > best[icao][0]:
            best[icao] = (score, name.strip(), "" if country == "\\N" else country.strip())

with open(sys.argv[2], "w", encoding="utf-8") as o:
    o.write("# ICAO\tAirline\tLand  (Quelle: OpenFlights, ODbL)\n")
    for icao in sorted(best):
        _, name, country = best[icao]
        o.write(f"{icao}\t{name}\t{country}\n")
print(f"{len(best)} airlines")
