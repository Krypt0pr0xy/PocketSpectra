#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Baut die Release-APK und legt sie auf den Branch "apk" (ein einziger Commit,
# wird jedes Mal ersetzt). Download am Handy:
#   https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk
# version.json dort liest die Update-Funktion der App.
set -euo pipefail
cd "$(dirname "$0")/.."
# the "direct" distribution: the only one with the in-app update (store builds have none)
if [ "${1:-}" != "--no-build" ]; then ./gradlew -q assembleDirectRelease; fi
APK=app/build/outputs/apk/direct/release/app-direct-release.apk
[ -f "$APK" ] || { echo "no signed $APK (keystore.properties missing?)" >&2; exit 1; }
VER=$(grep -oP 'versionName = "\K[^"]+' app/build.gradle.kts)
CODE=$(grep -oP 'versionCode = \K[0-9]+' app/build.gradle.kts)
REV=$(git rev-parse --short HEAD)
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
git -C "$TMP" init -q -b apk
cp "$APK" "$TMP/PocketSpectra.apk"
# every field is required by the app (update/UpdateRules.kt); the query names this file, so a
# CDN copy of the previous APK is never served for the new version.json
SHA=$( (sha256sum "$APK" 2>/dev/null || shasum -a 256 "$APK") | cut -d' ' -f1)
SIZE=$(wc -c < "$APK" | tr -d ' ')
[[ "$SHA" =~ ^[0-9a-f]{64}$ && "$SIZE" -gt 0 ]] || { echo "cannot hash $APK" >&2; exit 1; }
printf '{"versionCode":%s,"versionName":"%s","commit":"%s","sha256":"%s","size":%s,"url":"https://raw.githubusercontent.com/Krypt0pr0xy/PocketSpectra/apk/PocketSpectra.apk?sha=%s"}\n' \
  "$CODE" "$VER" "$REV" "$SHA" "$SIZE" "${SHA:0:16}" > "$TMP/version.json"
printf 'PocketSpectra %s (Commit %s)\n\nDownload: https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk\n' "$VER" "$REV" > "$TMP/README.md"
git -C "$TMP" add -A
git -C "$TMP" -c user.name="$(git config user.name)" -c user.email="$(git config user.email)" commit -qm "APK $VER ($REV)"
git fetch -q "$TMP" apk
git push -qf origin FETCH_HEAD:refs/heads/apk
echo "https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk"
