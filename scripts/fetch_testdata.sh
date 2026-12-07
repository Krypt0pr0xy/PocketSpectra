#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Downloads the real-world test recordings that are not stored in the repository (no licence
# statement at their source) into tests/data and checks them by SHA-256.
#   nexus_433.92M_250k.cu8      rtl_433_tests: tests/nexus/03/g027_433.92M_250k.cu8
#   acurite3n1_433.92M_250k.cu8 rtl_433_tests: tests/acurite/Acurite_3-in-1/02/g001_433.92M_250k.cu8
#   dab_melbourne_9A_2048k.cu8  sigidwiki.com DABplus9A.zip (SDR# I/Q WAV, 2.5 MS/s), converted
#                               to cu8 at 2.048 MS/s by tests/dab/convert_sdrsharp_wav.py
#                               (checked is the download: the converted file differs in single
#                               samples between NumPy/SciPy versions, so only its length is fixed)
# Usage: scripts/fetch_testdata.sh   (only missing files are fetched)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
D=$ROOT/tests/data
# a fixed commit of rtl_433_tests (2026-11-29), not the moving branch master
B=https://raw.githubusercontent.com/merbanan/rtl_433_tests/38fe4dabbe6e7646941f0e0802bf886796e3fc74/tests
mkdir -p "$D"

check() { # file sha256
  echo "$2  $D/$1" | sha256sum -c --quiet - || { echo "Prüfsumme falsch: $1"; rm -f "$D/$1"; exit 1; }
}

if [ ! -f "$D/nexus_433.92M_250k.cu8" ]; then
  curl -sSfLo "$D/nexus_433.92M_250k.cu8" "$B/nexus/03/g027_433.92M_250k.cu8"
  check nexus_433.92M_250k.cu8 c537b7416cc710dfd0d666cd8ff406ef24b5c57ea36a3d3a62cff4e12119002a
fi
if [ ! -f "$D/acurite3n1_433.92M_250k.cu8" ]; then
  curl -sSfLo "$D/acurite3n1_433.92M_250k.cu8" "$B/acurite/Acurite_3-in-1/02/g001_433.92M_250k.cu8"
  check acurite3n1_433.92M_250k.cu8 d3d964b90b3861ddeeed7edb4e982714bcbedba29f177fa31faaeec9cea6c641
fi
if [ ! -f "$D/dab_melbourne_9A_2048k.cu8" ]; then
  TMP=$(mktemp -d)
  curl -sSfLo "$TMP/dab.zip" https://www.sigidwiki.com/images/9/9f/DABplus9A.zip
  echo "abc086cfe05cce3707351162a4613b3f435212e78ac049948a9961c50fce5936  $TMP/dab.zip" | sha256sum -c --quiet - \
    || { echo "Prüfsumme falsch: DABplus9A.zip"; rm -rf "${TMP:?}"; exit 1; }
  unzip -q "$TMP/dab.zip" -d "$TMP"
  python3 -I "$ROOT/tests/dab/convert_sdrsharp_wav.py" "$TMP"/SDRSharp_*_IQ.wav "$D/dab_melbourne_9A_2048k.cu8" >/dev/null
  rm -rf "${TMP:?}"
  [ "$(wc -c < "$D/dab_melbourne_9A_2048k.cu8")" -eq 29313152 ] || { echo "Länge falsch: dab_melbourne_9A_2048k.cu8"; rm -f "$D/dab_melbourne_9A_2048k.cu8"; exit 1; }
fi
echo "Testaufnahmen vollständig: $D"
