#!/usr/bin/env bash
# Host-side DSP verification: compiles the analyzer headers (portable C++)
# against vendored pffft and runs known-signal assertions, including the
# EBU R128 -23 LUFS reference case.
set -euo pipefail
cd "$(dirname "$0")"
CPP=../app/src/main/cpp
BUILD=$(mktemp -d)
trap 'rm -rf "$BUILD"' EXIT

cc -O2 -msse2 -c "$CPP/third_party/pffft/pffft.c" -o "$BUILD/pffft.o"
c++ -O2 -std=c++20 dsp_test.cpp "$BUILD/pffft.o" -I"$CPP" -I"$CPP/third_party" -lm -o "$BUILD/dsp_test"
"$BUILD/dsp_test"
