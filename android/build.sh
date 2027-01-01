#!/bin/bash
# Build libnetopt_android.so + netopt-android.levipack
# Requires Android NDK (r27d verified). Set ANDROID_NDK_HOME or place NDK at
# ~/workspace/tools/android/android-ndk-r27d
set -e
cd "$(dirname "$0")"
NDK="${ANDROID_NDK_HOME:-$HOME/workspace/tools/android/android-ndk-r27d}"
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
mkdir -p dist/netopt-android
"$BIN/aarch64-linux-android28-clang++" -std=c++20 -O2 -fPIC \
  -fvisibility=hidden -fvisibility-inlines-hidden \
  -stdlib=libc++ -static-libstdc++ -shared \
  -I third_party -I src -I ../src \
  src/NetOptAndroid.cpp ../src/mod/Stats.cpp \
  -llog -ldl -Wl,-z,max-page-size=16384 -Wl,--unresolved-symbols=ignore-all \
  -o dist/netopt-android/libnetopt_android.so
cp manifest.json dist/netopt-android/
(cd dist/netopt-android && zip -q -r ../netopt-android.levipack manifest.json libnetopt_android.so)
echo "built dist/netopt-android.levipack"
