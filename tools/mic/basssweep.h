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
// The full-range sweep played to one speaker at a time, for wideresp.exe.
const double kWideF1 = 20.0, kWideF2 = 20000.0, kWideLen = 20.0, kWideLevel = 0.25;
inline double wideSweep(double t) { // t in seconds from the start of the sweep; unit amplitude
    if (t < 0 || t >= kWideLen) return 0;
    const double L = kWideLen / log(kWideF2 / kWideF1);
    const double fade = t < 0.3                ? 0.5 - 0.5 * cos(kPi * t / 0.3)
                        : kWideLen - t < 0.02 ? 0.5 - 0.5 * cos(kPi * (kWideLen - t) / 0.02)
                                              : 1.0;
    return fade * sin(2 * kPi * kWideF1 * L * (exp(t / L) - 1.0));
}
// A small steady offset on the two surround channels while a single speaker is measured. The plugin takes a
// signal there for a 5.1 source and passes every channel straight to its own speaker instead of upmixing; the
// receiver does not pass a steady offset on to the speakers. t is in seconds from the start of the marker.
inline double bedHold(double t) {
    const double on = -0.7, off = kSweepAt + kWideLen + 0.5, ramp = 0.2, level = 0.01;
    if (t < on || t > off + ramp) return 0;
    if (t < on + ramp) return level * (0.5 - 0.5 * cos(kPi * (t - on) / ramp));
    if (t > off) return level * (0.5 + 0.5 * cos(kPi * (t - off) / ramp));
    return level;
}
// After dividing a recording by the sweep, the k-th harmonic of the speakers' distortion lands this many seconds
// before the true response.
inline double harmonicLead(int k) { return kSweepLen / log(kF2 / kF1) * log((double)k); }
} // namespace basssweep
