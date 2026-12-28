#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Baut die Release-APK und legt sie auf den Branch "apk" (ein einziger Commit,
# wird jedes Mal ersetzt). Download am Handy:
#   https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk
# version.json dort liest die Update-Funktion der App.
set -euo pipefail
cd "$(dirname "$0")/.."
# version.json and the commit message name HEAD: the APK must be built from exactly that
[ -z "$(git status --porcelain --untracked-files=no)" ] || { echo "uncommitted changes: the APK would not be the commit it names (commit or stash first)" >&2; exit 1; }
# the "direct" distribution: the only one with the in-app update (store builds have none)
if [ "${1:-}" != "--no-build" ]; then ./gradlew -q assembleDirectRelease; fi
APK=app/build/outputs/apk/direct/release/app-direct-release.apk
[ -f "$APK" ] || { echo "no signed $APK (keystore.properties missing?)" >&2; exit 1; }
# POSIX sed, so it runs on macOS as on Linux (no grep -P)
VER=$(sed -n 's/^[[:space:]]*versionName = "\([^"]*\)".*/\1/p' app/build.gradle.kts | head -n1)
CODE=$(sed -n 's/^[[:space:]]*versionCode = \([0-9][0-9]*\).*/\1/p' app/build.gradle.kts | head -n1)
[[ -n "$VER" && "$CODE" =~ ^[0-9]+$ ]] || { echo "versionName/versionCode not found in app/build.gradle.kts" >&2; exit 1; }
REV=$(git rev-parse --short HEAD)
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
git -C "$TMP" init -q -b apk
cp "$APK" "$TMP/PocketSpectra.apk"
# every field is required by the app (update/UpdateRules.kt); the query names this file, so a
# CDN copy of the previous APK is never served for the new version.json
SHA=$( (sha256sum "$APK" 2>/dev/null || shasum -a 256 "$APK") | cut -d' ' -f1)
SIZE=$(wc -c < "$APK" | tr -d ' ')
[[ "$SHA" =~ ^[0-9a-f]{64}$ && "$SIZE" -gt 0 ]] || { echo "cannot hash $APK" >&2; exit 1; }
# what is new, shown in the app's update dialog: the store changelog of this versionCode per
# language (optional; an older app ignores the field)
NOTES=$(python3 -I - "$CODE" <<'PY'
import json, os, sys
code = sys.argv[1]
langs = {"de": "de-DE", "en": "en-US", "es": "es-ES", "fr": "fr-FR", "pt": "pt-BR", "zh": "zh-CN"}
notes = {}
for k, d in langs.items():
    f = f"fastlane/metadata/android/{d}/changelogs/{code}.txt"
    if os.path.isfile(f):
        t = open(f, encoding="utf-8").read().strip()
        if t:
            notes[k] = t
print(json.dumps(notes, ensure_ascii=False))
PY
)
[ "$NOTES" != "{}" ] || echo "note: no changelog for $CODE, the update dialog shows no summary" >&2
printf '{"versionCode":%s,"versionName":"%s","commit":"%s","sha256":"%s","size":%s,"url":"https://raw.githubusercontent.com/Krypt0pr0xy/PocketSpectra/apk/PocketSpectra.apk?sha=%s","notes":%s}\n' \
  "$CODE" "$VER" "$REV" "$SHA" "$SIZE" "${SHA:0:16}" "$NOTES" > "$TMP/version.json"
printf 'PocketSpectra %s (Commit %s)\n\nDownload: https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk\n' "$VER" "$REV" > "$TMP/README.md"
git -C "$TMP" add -A
git -C "$TMP" -c user.name="$(git config user.name)" -c user.email="$(git config user.email)" commit -qm "APK $VER ($REV)"
git fetch -q "$TMP" apk
git push -qf origin FETCH_HEAD:refs/heads/apk
echo "https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk"
