#!/bin/bash
# Builds and runs the PlayCheckRecorder host test. Run from anywhere: bash src/core/playcheck/test/build.sh [log copy]
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="$(mktemp -d)"
g++ -std=c++20 -O1 -Wall -Wextra -pthread -o "$out/recorder_test" "$here/recorder_test.cpp" "$here/../PlayCheckRecorder.cpp"
"$out/recorder_test"
if [ -n "$1" ]; then cp /tmp/playcheck_recorder_test.log "$1"; fi
rm -rf "$out"
