#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Installs everything needed to build Pocket Spectra on Debian/Ubuntu (as used on the build server).
# Needs root (apt-get). On other systems install the same by hand: JDK 17+, Android SDK with NDK
# and CMake 3.22.1, cmake, ninja, python3 with numpy, scipy and Pillow.
set -e
# resolved before any cd below: the script is usually started with a relative path
LP="$(cd "$(dirname "$0")/.." && pwd)/local.properties"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq openjdk-21-jdk-headless git unzip curl cmake ninja-build \
  pkg-config build-essential python3-numpy python3-scipy python3-pil  # Pillow: SSTV test pictures
SDK=${ANDROID_HOME:-/opt/android-sdk}
if [ ! -x $SDK/cmdline-tools/latest/bin/sdkmanager ]; then
  mkdir -p $SDK/cmdline-tools && cd $SDK/cmdline-tools
  curl -sSLo t.zip https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip
  unzip -q t.zip && mv cmdline-tools latest && rm t.zip
fi
yes | $SDK/cmdline-tools/latest/bin/sdkmanager --licenses >/dev/null || true
$SDK/cmdline-tools/latest/bin/sdkmanager "platform-tools" "platforms;android-36" "build-tools;35.0.0" \
  "ndk;27.0.12077973" "cmake;3.22.1"
# keep an existing local.properties (own SDK path), only add sdk.dir if missing
grep -q '^sdk.dir=' "$LP" 2>/dev/null || echo "sdk.dir=$SDK" >> "$LP"
echo "Fertig. Bauen mit: ./gradlew assembleRelease"
