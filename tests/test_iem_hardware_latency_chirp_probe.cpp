/*
 * ChronoIEM v2.0 Certification Test 4: HardwareLatencyProbe Fractional Chirp Correlator
 * Passes 1..12 kHz 15 ms chirp through a fractional delay of exactly 4.62 ms (221.76 samples @ 48 kHz)
 * plus -35 dBFS ambient noise and verifies accuracy <= +/-0.02 ms (<= 1 sample)!
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_latency_probe.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr double kTrueDelayMs = 4.62;
    constexpr double kTrueDelaySmp = (kTrueDelayMs * 0.001) * static_cast<double>(kSr); /* 221.76 samples */

    chrono::iem::HardwareLatencyProbe probe(kSr, 15.0);
    const auto &ref = probe.chirp_reference();

    std::vector<float> recorded(ref.size() + 1024u, 0.0f);
    /* Apply exact fractional delay via 16-tap windowed-sinc interpolation */
    constexpr double kPi = 3.14159265358979323846;
    for (size_t i = 0; i < recorded.size(); ++i) {
        const double src_pos = static_cast<double>(i) - kTrueDelaySmp;
        const int base = static_cast<int>(std::floor(src_pos));
        double acc = 0.0;
        for (int k = -7; k <= 8; ++k) {
            const int idx = base + k;
            if (idx < 0 || idx >= static_cast<int>(ref.size())) continue;
            const double x = src_pos - static_cast<double>(idx);
            const double sinc = (std::fabs(x) < 1e-9) ? 1.0 : (std::sin(kPi * x) / (kPi * x));
            const double win  = 0.5 + 0.5 * std::cos(kPi * x / 8.0);
            acc += static_cast<double>(ref[static_cast<size_t>(idx)]) * sinc * win;
        }
        recorded[i] = static_cast<float>(acc);
    }

    /* Add -35 dBFS background noise (~0.01778 peak) */
    uint32_t rng = 0xDEADBEEFu;
    for (float &s : recorded) {
        rng = rng * 1664525u + 1013904223u;
        const float n = (static_cast<float>(rng >> 8) / 8388608.0f - 1.0f) * 0.01778f;
        s += n;
    }

    const auto res = probe.measure_delay(recorded.data(), recorded.size());
    const double err_ms = std::fabs(res.delay_ms - kTrueDelayMs);
    const double err_smp = std::fabs(res.delay_samples - kTrueDelaySmp);
    const int failures = (!res.valid || err_ms > 0.02) ? 1 : 0;

    std::printf("IEM_CHIRP_PROBE true_ms=%.4f meas_ms=%.4f err_ms=%.5f err_smp=%.3f peak=%.3f failures=%d\n",
                kTrueDelayMs, res.delay_ms, err_ms, err_smp, res.correlation_peak, failures);
    return failures;
}
