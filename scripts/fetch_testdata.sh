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
# Usage: scripts/fetch_testdata.sh [ism] [dab]   (missing, wrong or outdated files are fetched; the
#                                                 others are checked and kept)
# Without an argument all three; "ism" only the two sensor recordings (no NumPy/SciPy, no DAB
# download), "dab" only the DAB one.
set -e
WANT=" ${*:-ism dab} "
for w in $WANT; do case $w in ism|dab) ;; *) echo "Unbekannt: $w (ism, dab)"; exit 2 ;; esac; done
ROOT=$(cd "$(dirname "$0")/.." && pwd)
D=$ROOT/tests/data
# a fixed commit of rtl_433_tests (2026-11-29), not the moving branch master
B=https://raw.githubusercontent.com/merbanan/rtl_433_tests/38fe4dabbe6e7646941f0e0802bf886796e3fc74/tests
mkdir -p "$D"

sha() { (sha256sum "$1" 2>/dev/null || shasum -a 256 "$1") | cut -d' ' -f1; }

# A file that is already there (an earlier run, or CI's cache) is checked like a download: a
# wrong or outdated one is fetched again, never used.
fetch() { # file url sha256
  if [ -f "$D/$1" ] && [ "$(sha "$D/$1")" != "$3" ]; then
    echo "Prüfsumme falsch, lade neu: $1"; rm -f "$D/$1"
  fi
  if [ ! -f "$D/$1" ]; then
    curl -sSfLo "$D/$1" "$2"
    [ "$(sha "$D/$1")" = "$3" ] || { echo "Prüfsumme falsch: $1"; rm -f "$D/$1"; exit 1; }
  fi
}

case "$WANT" in *" ism "*)
fetch nexus_433.92M_250k.cu8 "$B/nexus/03/g027_433.92M_250k.cu8" c537b7416cc710dfd0d666cd8ff406ef24b5c57ea36a3d3a62cff4e12119002a
fetch acurite3n1_433.92M_250k.cu8 "$B/acurite/Acurite_3-in-1/02/g001_433.92M_250k.cu8" d3d964b90b3861ddeeed7edb4e982714bcbedba29f177fa31faaeec9cea6c641
;; esac

# The DAB file is converted, and its bytes depend on the NumPy/SciPy version, so it has no fixed
# hash. Its inputs do: the download's hash and the converter. They are written next to it
# (.inputs) and the file is converted again when they differ or its length is wrong.
DAB=dab_melbourne_9A_2048k.cu8
ZIP_SHA=abc086cfe05cce3707351162a4613b3f435212e78ac049948a9961c50fce5936
CONV=$ROOT/tests/dab/convert_sdrsharp_wav.py
INPUTS="zip $ZIP_SHA converter $(sha "$CONV")"
case "$WANT" in *" dab "*) ;; *) echo "Testaufnahmen vollständig (ism): $D"; exit 0 ;; esac
if [ -f "$D/$DAB" ] && { [ "$(cat "$D/$DAB.inputs" 2>/dev/null)" != "$INPUTS" ] || [ "$(wc -c < "$D/$DAB")" -ne 29313152 ]; }; then
  echo "Umrechnung veraltet, rechne neu: $DAB"; rm -f "$D/$DAB" "$D/$DAB.inputs"
fi
if [ ! -f "$D/$DAB" ]; then
  TMP=$(mktemp -d)
  curl -sSfLo "$TMP/dab.zip" https://www.sigidwiki.com/images/9/9f/DABplus9A.zip
  [ "$(sha "$TMP/dab.zip")" = "$ZIP_SHA" ] || { echo "Prüfsumme falsch: DABplus9A.zip"; rm -rf "${TMP:?}"; exit 1; }
  unzip -q "$TMP/dab.zip" -d "$TMP"
  python3 -I "$CONV" "$TMP"/SDRSharp_*_IQ.wav "$D/$DAB" >/dev/null
  rm -rf "${TMP:?}"
  [ "$(wc -c < "$D/$DAB")" -eq 29313152 ] || { echo "Länge falsch: $DAB"; rm -f "$D/$DAB"; exit 1; }
  echo "$INPUTS" > "$D/$DAB.inputs"
fi
echo "Testaufnahmen vollständig: $D"
