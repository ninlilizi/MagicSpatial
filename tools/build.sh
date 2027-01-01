#!/usr/bin/env bash
# Builds the measuring tools into build/TimingTest. Run from Git Bash with cl.exe on PATH
# (a Visual Studio developer prompt, or after vcvars64.bat).
# The bench programs compile the plugin's own sources from src/, or from the source root
# given as the first argument, which is how variant.sh measures an edited copy.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd -W)"
SRC="${1:-$ROOT}"
SUFFIX="${2:-}"
OUT="$ROOT/build/TimingTest"
mkdir -p "$OUT/obj"
cd "$OUT/obj"

FLAGS="-nologo -std:c++17 -O2 -EHsc -DNOMINMAX -DUNICODE -D_UNICODE"
quiet() { "$@" 2>&1 | grep -iE " error |fatal|unresolved" || true; }

if [ -z "$SUFFIX" ]; then
    for t in compare analyse basscmp bassresp wideresp; do
        quiet cl $FLAGS "$ROOT/tools/mic/$t.cpp" -Fe:"$t.exe"
    done
    quiet cl $FLAGS "$ROOT/tools/mic/record.cpp" -Fe:"record.exe" ole32.lib
fi

P="$SRC/src/processing"
PLUGIN="$SRC/src/vst/MagicSpatialVst.cpp $P/Biquad.cpp $P/Decorrelator.cpp $P/FeedbackDiffuser.cpp
        $P/UpmixEngine.cpp $P/StereoUpmixer.cpp $P/EnhancedStereoUpmixer.cpp $P/SpectralSeparator.cpp
        $P/MultibandSplitter.cpp $P/TransientDetector.cpp $P/StereoCorrelationAnalyzer.cpp
        $P/Surround51Upmixer.cpp $P/Surround71Upmixer.cpp"
for t in scene bands; do
    quiet cl $FLAGS -I "$SRC/src" "$ROOT/tools/bench/$t.cpp" "$ROOT/tools/bench/StubWriter.cpp" $PLUGIN \
        -Fe:"$t$SUFFIX.exe" user32.lib comctl32.lib gdi32.lib ole32.lib shell32.lib
done
mv -f ./*.exe "$OUT/"
echo "built into $OUT"
