/*
 * Test 12: 96 kHz Mobile MMAP DAC Upsampling (48 kHz Network -> 96 kHz Direct-in-Callback ASRC)
 * Verifies:
 *   - 48 kHz CMON2 stream (N=24 = 0.50 ms) seamlessly upsampled to 96 kHz DAC (burst = 96 frames = 1.00 ms)
 *   - Pure 1 kHz sine output with THD+N > 90 dB (zero aliasing!)
 *   - Strictly rt_alloc == 0 inside render_audio_rt()
 *   - Total True E2E budget < 3.50 ms (0.50 frame + 0.60 air + 0.75 playout + 1.00 DAC = 2.85 ms)
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_client.hpp"
#include "iem_server.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

namespace {
std::atomic<uint64_t> g_rt_allocs{ 0u };
std::atomic<bool>     g_rt_guard{ false };
}

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    using namespace chrono::iem;

    constexpr uint32_t kNetSr    = 48000u;
    constexpr uint32_t kDacSr    = 96000u;
    constexpr uint32_t kNetFrame = 24u;  /* 0.50 ms @ 48 kHz */
    constexpr uint32_t kDacFrame = 48u;  /* 0.50 ms @ 96 kHz (or 96 = 1.00 ms burst) */
    constexpr double   kFreqHz   = 1000.0;
    constexpr double   kTwoPi    = 6.28318530717958647692;

    ChronoIemServer srv(kNetSr, kNetFrame);
    srv.set_codec(CMON2_CODEC_PCM24_PACKED); /* lossless 24-bit for pure ASRC THD+N measurement */
    srv.set_twin_tail_enabled(false);

    ChronoIemClient cli(kNetSr, 0u, CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);
    cli.set_asrc_mode(IEM_ASRC_TURBO_8TAP);
    cli.set_output_sample_rate(kDacSr);
    cli.set_target_fill_samples(48u, 96u);   /* 1.00 ms pre-render / 0.50 ms post-render (0.75 ms avg) */
    cli.set_net_oneway_ms_estimate(0.60f);
    cli.set_dac_hw_ms(1.00f);                /* 96 frames @ 96 kHz = 1.00 ms HW DAC! */

    std::vector<float> in_l(kNetFrame), in_r(kNetFrame);
    std::vector<float> out_l(kDacFrame), out_r(kDacFrame);
    std::vector<float> captured;
    captured.reserve(400u * kDacFrame);
    uint8_t pkt[CMON2_MAX_AUDIO_PACKET + 16u]{};

    /* Prime and settle PI-PLL to exact 0 ppm lock (1000 blocks = 0.5 s) */
    uint64_t sample_idx = 0u;
    auto push_net_pkt = [&]() {
        for (uint32_t i = 0u; i < kNetFrame; ++i) {
            const float s = 0.5f * static_cast<float>(std::sin(kTwoPi * kFreqHz * static_cast<double>(sample_idx + i) / static_cast<double>(kNetSr)));
            in_l[i] = s; in_r[i] = s;
        }
        sample_idx += kNetFrame;
        const size_t n = srv.encode_bus_packet_rt(0u, in_l.data(), in_r.data(), kNetFrame, sample_idx * 20833ULL, pkt, sizeof(pkt));
        cli.ingest_packet(pkt, n, sample_idx * 20833ULL + 600000ULL);
    };
    push_net_pkt();
    push_net_pkt();
    for (uint32_t w = 0u; w < 12000u; ++w) {
        push_net_pkt();
        cli.render_audio_rt(out_l.data(), out_r.data(), kDacFrame);
    }

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);

    for (uint32_t blk = 0u; blk < 300u; ++blk) {
        push_net_pkt();
        cli.render_audio_rt(out_l.data(), out_r.data(), kDacFrame);
        for (uint32_t i = 0u; i < kDacFrame; ++i) {
            captured.push_back(out_l[i]);
        }
    }

    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_relaxed);

    /* Measure THD+N of steady-state 96 kHz output (exact fundamental fit around 1 kHz ±50 ppm) */
    const size_t start = 2400u;
    const size_t N = 4800u; /* 50 cycles @ 1 kHz */
    auto eval_thdn = [&](double freq) -> double {
        double re = 0.0, im = 0.0, total_p = 0.0;
        for (size_t i = 0u; i < N; ++i) {
            const double x = static_cast<double>(captured[start + i]);
            const double ph = kTwoPi * freq * static_cast<double>(i) / static_cast<double>(kDacSr);
            re += x * std::cos(ph);
            im += x * std::sin(ph);
            total_p += x * x;
        }
        const double a_cos = (2.0 / static_cast<double>(N)) * re;
        const double a_sin = (2.0 / static_cast<double>(N)) * im;
        double err_p = 0.0;
        for (size_t i = 0u; i < N; ++i) {
            const double ph = kTwoPi * freq * static_cast<double>(i) / static_cast<double>(kDacSr);
            const double fit = a_cos * std::cos(ph) + a_sin * std::sin(ph);
            const double d = static_cast<double>(captured[start + i]) - fit;
            err_p += d * d;
        }
        return 10.0 * std::log10(total_p / std::max(err_p, 1e-18));
    };

    double best_f = kFreqHz;
    double thdn_db = eval_thdn(kFreqHz);
    for (int step = -50; step <= 50; ++step) {
        const double f = kFreqHz * (1.0 + static_cast<double>(step) * 1e-6);
        const double v = eval_thdn(f);
        if (v > thdn_db) { thdn_db = v; best_f = f; }
    }
    (void)best_f;

    ChronoIemTelemetry tel{};
    cli.get_telemetry(tel);

    if (rt_allocs != 0u || thdn_db < 90.0 || tel.total_iem_ms >= 3.50f) {
        std::fprintf(stderr, "FAIL: 96kHz DAC upsample rt_alloc=%llu thdn=%.2f dB total_e2e=%.2f ms (fill=%u rx=%u plc=%u snaps=%u ppm=%.1f) s0..3=%.4f %.4f %.4f %.4f\n",
                     static_cast<unsigned long long>(rt_allocs), thdn_db, tel.total_iem_ms,
                     tel.buf_fill_samples, tel.packets_received, tel.packets_plc_concealed, tel.buffer_snaps, tel.pll_ppm_offset,
                     captured[start], captured[start+1], captured[start+2], captured[start+3]);
        return 1;
    }

    std::printf("[PASS] test_iem_96khz_dac_upsample_e2e: 48k->96k 8-tap ASRC THD+N=%.2f dB (>90 dB) rt_alloc=0 true_e2e=%.2f ms (<3.50 ms)\n",
                thdn_db, tel.total_iem_ms);
    return 0;
}
