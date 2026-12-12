#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds the release APKs of one tag (or commit) from a fresh clone, so that what is published is
# exactly what the tag contains: no uncommitted change, no state of an earlier incremental build.
#
#   scripts/build-release.sh v1.14.3            unsigned APKs (what F-Droid rebuilds and compares)
#   KEYSTORE=keystore.properties scripts/build-release.sh v1.14.3
#                                               signed with the release key (storeFile in that file
#                                               must be an absolute path)
#
# Output in releases/<version>/: PocketSpectra-<version>.apk (the store build: no in-app update),
# and, once the app has the "direct" distribution, PocketSpectra-<version>-direct.apk (with the
# in-app update, for the apk branch only), plus SHA256SUMS. See docs/RELEASE.md.
set -euo pipefail
REF=${1:?usage: build-release.sh <tag or commit>}
# KEYSTORE as given, relative to where the script was started: made absolute before any cd
if [ -n "${KEYSTORE:-}" ]; then
  [ -f "$KEYSTORE" ] || { echo "KEYSTORE: no file $KEYSTORE" >&2; exit 1; }
  KEYSTORE="$(cd "$(dirname "$KEYSTORE")" && pwd -P)/$(basename "$KEYSTORE")"
fi
cd "$(dirname "$0")/.."
SRC=$(pwd)
# the resolved path: on macOS the temporary folder is reached through a symbolic link, and a
# native build whose source path is spelled two ways keeps the real one in its debug info
WORK=$(cd "$(mktemp -d)" && pwd -P); trap 'rm -rf "$WORK"' EXIT
git clone -q --no-local "$SRC" "$WORK/src"
git -C "$WORK/src" -c advice.detachedHead=false checkout -q "$REF"
cd "$WORK/src"

VER=$(sed -n 's/^ *versionName = "\([^"]*\)".*/\1/p' app/build.gradle.kts | head -1)
[ -n "$VER" ] || { echo "no versionName in app/build.gradle.kts" >&2; exit 1; }
if [ "${REF#v}" != "$REF" ] && [ "v$VER" != "$REF" ]; then
  echo "tag $REF does not match versionName $VER" >&2; exit 1
fi
[ -f "$SRC/local.properties" ] && cp "$SRC/local.properties" .
if [ -n "${KEYSTORE:-}" ]; then cp "$KEYSTORE" keystore.properties; fi

# a fresh daemon and no build cache: nothing from earlier builds on this machine goes into the APK
GRADLE=(./gradlew --no-daemon --no-build-cache)
OUT="$SRC/releases/$VER"; mkdir -p "$OUT"
SUFFIX=$([ -n "${KEYSTORE:-}" ] && echo "" || echo "-unsigned")
if grep -q 'create("direct")' app/build.gradle.kts; then
  "${GRADLE[@]}" assembleStoreRelease assembleDirectRelease
  cp app/build/outputs/apk/store/release/app-store-release$SUFFIX.apk "$OUT/PocketSpectra-$VER.apk"
  cp app/build/outputs/apk/direct/release/app-direct-release$SUFFIX.apk "$OUT/PocketSpectra-$VER-direct.apk"
else
  "${GRADLE[@]}" assembleRelease
  cp app/build/outputs/apk/release/app-release$SUFFIX.apk "$OUT/PocketSpectra-$VER.apk"
fi
cd "$OUT"
(sha256sum PocketSpectra-*.apk 2>/dev/null || shasum -a 256 PocketSpectra-*.apk) > SHA256SUMS
cat SHA256SUMS
echo "built $REF ($(git -C "$WORK/src" rev-parse HEAD)) into $OUT"
