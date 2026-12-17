#!/usr/bin/env bash
# variant.sh <name> <file under src/> <sed expression> <music.wav> [...]
# Measures one change without touching the source: copies src/, applies the sed expression to the one
# file, builds the bench against the copy as scene_<name>.exe and bands_<name>.exe, and runs bench.sh.
# Example: tools/variant.sh duck6 vst/MagicSpatialVst.h 's/kHeightDuckDepth     = 0.75f/kHeightDuckDepth     = 0.50f/' track.wav
set -e
name="$1"; file="$2"; expr="$3"; shift 3
TOOLS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$TOOLS/.." && pwd)"
VAR="$ROOT/build/TimingTest/variant_$name"
rm -rf "$VAR"; mkdir -p "$VAR"; cp -r "$ROOT/src" "$VAR/src"
before=$(md5sum "$VAR/src/$file"); sed -i "$expr" "$VAR/src/$file"; after=$(md5sum "$VAR/src/$file")
if [ "$before" = "$after" ]; then echo "the edit did not apply to $file"; exit 1; fi
bash "$TOOLS/build.sh" "$(cd "$VAR" && pwd -W)" "_$name" > /dev/null
BENCH_SUFFIX="_$name" bash "$TOOLS/bench.sh" "$@"
