#!/bin/bash
# Cross-compiles the external decoders as Android executables and installs them as
# lib<name>.so into app/src/main/jniLibs/<abi>/ (Android may only exec files from nativeLibraryDir).
#   rtl_433    -> librtl_433.so   (433/868 MHz sensors + signal analysis)
#   dump1090   -> libdump1090.so  (ADS-B, 1090 MHz)
#   multimon-ng-> libmultimon.so  (POCSAG pager)
#   meteor_demod  -> libmeteor_demod.so   (Meteor LRPT QPSK demodulator)
#   meteor_decode -> libmeteor_decode.so  (Meteor LRPT decoder -> BMP)
# Usage: scripts/build_tools.sh [rtl_433|dump1090|multimon ...]   (default: all)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
# SDK from ANDROID_HOME / ANDROID_SDK_ROOT / local.properties, else /opt/android-sdk; NDK version as
# in app/build.gradle.kts. Each one can be given directly (ANDROID_NDK, CMAKE, NINJA).
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$(sed -n 's/^sdk\.dir=//p' "$ROOT/local.properties" 2>/dev/null)}}
SDK=${SDK:-/opt/android-sdk}
NDK_VERSION=$(sed -n 's/.*ndkVersion = "\(.*\)".*/\1/p' "$ROOT/app/build.gradle.kts")
NDK=${ANDROID_NDK:-$SDK/ndk/$NDK_VERSION}
CMAKE=${CMAKE:-$SDK/cmake/3.22.1/bin/cmake}
NINJA=${NINJA:-$SDK/cmake/3.22.1/bin/ninja}
API=28
case "$(uname -s)" in
  Darwin) HOST_TAG=darwin-x86_64 ;;  # also Apple silicon (the NDK ships universal binaries there)
  *)      HOST_TAG=linux-x86_64 ;;
esac
TC=$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin
for x in "$TC/clang" "$CMAKE" "$NINJA"; do
  [ -x "$x" ] || { echo "nicht gefunden: $x (ANDROID_HOME, ANDROID_NDK, CMAKE oder NINJA setzen)"; exit 1; }
done
# The NDK must be the version of app/build.gradle.kts: another one gives other programs.
# (GitHub's runners set ANDROID_NDK to the newest NDK of their image.)
NDK_FOUND=$(sed -n 's/^Pkg\.Revision *= *//p' "$NDK/source.properties" 2>/dev/null)
[ "$NDK_FOUND" = "$NDK_VERSION" ] || { echo "NDK $NDK_FOUND in $NDK, erwartet $NDK_VERSION (ANDROID_NDK zeigt auf eine andere Version?)"; exit 1; }
TOOLS=${*:-rtl_433 dump1090 multimon meteor_demod meteor_decode}
# __FILE__ relative to the repository: no build machine path in the binaries
PREFIX_MAP="-ffile-prefix-map=$ROOT=."
# No debug information (the NDK's CMake toolchain adds -g): it is stripped anyway, but its paths
# (checkout, NDK, build directory) would go into the build ID, which stays in the program.
NO_DEBUG="-g0"
# 16 KB page size (Android 15+ devices, required by Google Play): LOAD segments aligned to 16 KB
PAGE_LD="-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384"
ABIS=${ABIS:-arm64-v8a armeabi-v7a x86_64}

cmake_build() { # src builddir abi target extra...
  local src=$1 b=$2 abi=$3 target=$4; shift 4
  $CMAKE -S $src -B $b -G Ninja -DCMAKE_MAKE_PROGRAM=$NINJA \
    -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=$abi -DANDROID_PLATFORM=android-$API -DCMAKE_BUILD_TYPE=Release \
    -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON -DCMAKE_C_FLAGS="$PREFIX_MAP $NO_DEBUG" -DCMAKE_CXX_FLAGS="$PREFIX_MAP $NO_DEBUG" \
    -DCMAKE_EXE_LINKER_FLAGS="$PAGE_LD" "$@" >/dev/null
  $CMAKE --build $b --target $target >/dev/null
}

install_bin() { # binary abi name
  mkdir -p $ROOT/app/src/main/jniLibs/$2
  $TC/llvm-strip -o $ROOT/app/src/main/jniLibs/$2/lib$3.so $1
  echo "  $2/lib$3.so"
}

for ABI in $ABIS; do
  case $ABI in
    arm64-v8a)   TRIPLE=aarch64-linux-android; ARCH=aarch64 ;;
    armeabi-v7a) TRIPLE=armv7a-linux-androideabi; ARCH=generic ;;  # starch arm mix uses gcc-only -march flags
    x86_64)      TRIPLE=x86_64-linux-android; ARCH=x86_64 ;;
  esac
  CC="$TC/clang --target=$TRIPLE$API"
  echo "== $ABI"
  for T in $TOOLS; do
    case $T in
      rtl_433)
        # built from a copy outside the repository: rtl_433's CMake would otherwise stamp the
        # app's own git commit and the build time into the program (not reproducible)
        if [ -z "$RTL433_SRC" ]; then RTL433_SRC=$(mktemp -d); trap 'rm -rf "${RTL433_SRC:?}"' EXIT; fi
        SRC=$RTL433_SRC
        [ -f "$SRC/CMakeLists.txt" ] || cp -r "$ROOT/third_party/rtl_433/." "$SRC/"
        B=$ROOT/build/rtl433-$ABI
        rm -rf "${B:?}"
        PREFIX_MAP="-ffile-prefix-map=$SRC=./third_party/rtl_433" cmake_build "$SRC" $B $ABI rtl_433 \
          -DENABLE_RTLSDR=OFF -DENABLE_SOAPYSDR=OFF -DENABLE_OPENSSL=OFF -DBUILD_TESTING=OFF -DBUILD_DOCUMENTATION=OFF
        install_bin $B/src/rtl_433 $ABI rtl_433 ;;
      dump1090)
        # in-tree Makefile build -> work on a copy per ABI
        B=$ROOT/build/dump1090-$ABI
        mkdir -p $ROOT/build && rm -rf $B && cp -r $ROOT/third_party/dump1090 $B
        make -C $B -j"$(getconf _NPROCESSORS_ONLN)" dump1090 CC="$CC" UNAME=Linux ARCH=$ARCH \
          RTLSDR=no BLADERF=no HACKRF=no LIMESDR=no SOAPYSDR=no DUMP1090_VERSION=pocketspectra \
          CPPFLAGS="$PREFIX_MAP -I$ROOT/scripts/android_stubs -DHWCAP_ARM_NEON=4096 -DHWCAP_ARM_VFPv4=65536" DUMP1090_CFLAGS="-std=c11 -fno-common -w" \
          LDFLAGS="$PAGE_LD" LIBS="-lm" LIBS_CURSES= >/dev/null
        install_bin $B/dump1090 $ABI dump1090 ;;
      multimon)
        B=$ROOT/build/multimon-$ABI
        cmake_build $ROOT/third_party/multimon-ng $B $ABI multimon-ng -DX11_SUPPORT=OFF -DPULSE_AUDIO_SUPPORT=OFF -DBUILD_TESTING=OFF
        install_bin $B/multimon-ng $ABI multimon ;;
      meteor_demod|meteor_decode)
        B=$ROOT/build/$T-$ABI
        cmake_build $ROOT/third_party/$T $B $ABI $T -DENABLE_TUI=OFF -DUSE_PNG=OFF
        install_bin $B/$T $ABI $T ;;
    esac
  done
done

# Provenance of the committed programs: checksums and the tools they were built with
# (NativeLibsTest checks that the files match SHA256SUMS).
(
  cd "$ROOT/app/src/main/jniLibs"
  find . -name '*.so' | sort | xargs sha256sum | sed 's| \./| |' > SHA256SUMS
  {
    echo "Gebaut mit scripts/build_tools.sh aus third_party/ (Stände: docs/THIRD_PARTY.md)"
    echo "NDK $NDK_VERSION ($HOST_TAG), API $API, $("$CMAKE" --version | head -1)"
    echo "Flags: -ffile-prefix-map=<Repository>=., $NO_DEBUG, $PAGE_LD, CMake Release"
  } > BUILD-INFO.txt
)
echo "  SHA256SUMS, BUILD-INFO.txt"
