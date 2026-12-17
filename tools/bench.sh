#!/usr/bin/env bash
# bench.sh <music.wav> [...] : the standard figures for each track, from the plugin as built by build.sh.
# Prints the known-ingredient scene once, then per track the group levels, the left-right lean, the band
# chart against plain stereo, and where any feed exceeds the output stage's soft knee.
set -e
OUT="$(cd "$(dirname "$0")/.." && pwd)/build/TimingTest"
SUFFIX="${BENCH_SUFFIX:-}"
"$OUT/scene$SUFFIX.exe" | sed -n '1,12p'
for wav in "$@"; do
    echo
    echo "=== $wav"
    "$OUT/scene$SUFFIX.exe" "$wav" | sed -n '/PART 2/,$p'
    NOSHAPE=1 "$OUT/bands$SUFFIX.exe" "$wav" | tail -n +3
    PEAKS=1 "$OUT/bands$SUFFIX.exe" "$wav" | tail -n +3 | grep -v "over 0.90 for 0.0 ms" || true
done
