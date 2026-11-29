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
NDK=${ANDROID_NDK:-/opt/android-sdk/ndk/27.0.12077973}
CMAKE=${CMAKE:-/opt/android-sdk/cmake/3.22.1/bin/cmake}
NINJA=/opt/android-sdk/cmake/3.22.1/bin/ninja
API=28
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
TOOLS=${*:-rtl_433 dump1090 multimon meteor_demod meteor_decode}
# __FILE__ relative to the repository: no build machine path in the binaries
PREFIX_MAP="-ffile-prefix-map=$ROOT=."
# 16 KB page size (Android 15+ devices, required by Google Play): LOAD segments aligned to 16 KB
PAGE_LD="-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384"
ABIS=${ABIS:-arm64-v8a armeabi-v7a x86_64}

cmake_build() { # src builddir abi target extra...
  local src=$1 b=$2 abi=$3 target=$4; shift 4
  $CMAKE -S $src -B $b -G Ninja -DCMAKE_MAKE_PROGRAM=$NINJA \
    -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=$abi -DANDROID_PLATFORM=android-$API -DCMAKE_BUILD_TYPE=Release \
    -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON -DCMAKE_C_FLAGS="$PREFIX_MAP" -DCMAKE_CXX_FLAGS="$PREFIX_MAP" \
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
        B=$ROOT/build/rtl433-$ABI
        cmake_build $ROOT/third_party/rtl_433 $B $ABI rtl_433 \
          -DENABLE_RTLSDR=OFF -DENABLE_SOAPYSDR=OFF -DENABLE_OPENSSL=OFF -DBUILD_TESTING=OFF -DBUILD_DOCUMENTATION=OFF
        install_bin $B/src/rtl_433 $ABI rtl_433 ;;
      dump1090)
        # in-tree Makefile build -> work on a copy per ABI
        B=$ROOT/build/dump1090-$ABI
        mkdir -p $ROOT/build && rm -rf $B && cp -r $ROOT/third_party/dump1090 $B
        make -C $B -j$(nproc) dump1090 CC="$CC" UNAME=Linux ARCH=$ARCH \
          RTLSDR=no BLADERF=no HACKRF=no LIMESDR=no SOAPYSDR=no DUMP1090_VERSION=pocketspectra \
          CPPFLAGS="$PREFIX_MAP -I$ROOT/scripts/android_stubs -DHWCAP_ARM_NEON=4096 -DHWCAP_ARM_VFPv4=65536" DUMP1090_CFLAGS="-std=c11 -fno-common -w" \
          LDFLAGS="$PAGE_LD" LIBS="-lm" LIBS_CURSES= >/dev/null
        install_bin $B/dump1090 $ABI dump1090 ;;
      multimon)
        B=$ROOT/build/multimon-$ABI
        cmake_build $ROOT/third_party/multimon-ng $B $ABI multimon-ng -DX11_SUPPORT=OFF -DPULSE_AUDIO_SUPPORT=OFF
        install_bin $B/multimon-ng $ABI multimon ;;
      meteor_demod|meteor_decode)
        B=$ROOT/build/$T-$ABI
        cmake_build $ROOT/third_party/$T $B $ABI $T -DENABLE_TUI=OFF -DUSE_PNG=OFF
        install_bin $B/$T $ABI $T ;;
    esac
  done
done
