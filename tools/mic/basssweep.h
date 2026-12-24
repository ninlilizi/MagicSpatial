// The bass sweep shared by record.exe, which plays it, and bassresp.exe, which looks for it in a recording.
#pragma once
#include <cmath>
namespace basssweep {
const double kPi = 3.14159265358979323846;
const double kQuiet = 3.0;       // seconds of silence before anything plays, for measuring the room's noise
const double kMarkerLen = 0.020; // a 500 Hz - 8 kHz chirp from the main speakers, as a time reference
const double kSweepAt = 0.5;     // seconds from the start of the marker to the start of the sweep
const double kSweepLen = 24.0;
const double kF1 = 12.0, kF2 = 700.0;
const double kLevel = 0.4;
inline double marker(double t) { // t in seconds from the start of the marker
    if (t < 0 || t >= kMarkerLen) return 0;
    const double k = 7500.0 / kMarkerLen;
    return 0.25 * (0.5 - 0.5 * cos(2 * kPi * t / kMarkerLen)) * sin(2 * kPi * (500 * t + 0.5 * k * t * t));
}
inline double sweep(double t) { // t in seconds from the start of the sweep; unit amplitude, rising in pitch
    if (t < 0 || t >= kSweepLen) return 0;
    const double L = kSweepLen / log(kF2 / kF1);
    const double fade = t < 0.3                 ? 0.5 - 0.5 * cos(kPi * t / 0.3)
                        : kSweepLen - t < 0.05 ? 0.5 - 0.5 * cos(kPi * (kSweepLen - t) / 0.05)
                                               : 1.0;
    return fade * sin(2 * kPi * kF1 * L * (exp(t / L) - 1.0));
}
// After dividing a recording by the sweep, the k-th harmonic of the speakers' distortion lands this many seconds
// before the true response.
inline double harmonicLead(int k) { return kSweepLen / log(kF2 / kF1) * log((double)k); }
} // namespace basssweep
