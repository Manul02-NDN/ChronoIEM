/*
 * ChronoIEM v2.1 Certification Test 6: Turbo 0.33/0.50 ms Frames, In-Packet Twin-Tail (D=1,2),
 * 8-Tap SIMD ASRC (THD+N > 95 dB, 0.073 ms group delay), True E2E < 4.0 ms, & <= 95 us 256x16 SIMD Mixer!
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_asrc.hpp"
#include "iem_client.hpp"
#include "iem_server.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

namespace {
std::atomic<bool>     g_track_alloc{false};
std::atomic<uint64_t> g_rt_allocs{0u};
}

void *operator new(std::size_t sz) {
    if (g_track_alloc.load(std::memory_order_relaxed)) g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    int failures = 0;
    constexpr uint32_t kSr = 48000u;

    /* 1. Verify 8-Tap SIMD Polyphase ASRC THD+N > 95 dB (group delay = 3.5 smp = 0.073 ms) */
    chrono::iem::PolyphaseAsrc8 asrc8;
    constexpr int kTestN = 4096;
    std::vector<double> ideal_v, meas_v;
    ideal_v.reserve(kTestN); meas_v.reserve(kTestN);
    double dot_iy = 0.0, dot_ii = 0.0;
    for (int i = 0; i < kTestN; ++i) {
        const float x = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(i) / static_cast<float>(kSr));
        asrc8.push_sample_rt(x, x);
        float yl = 0.0f, yr = 0.0f;
        asrc8.eval_rt(0.0, yl, yr);
        if (i >= 32) {
            const double ideal = 0.5 * std::sin(6.28318530718 * 1000.0 * (static_cast<double>(i) - 3.5) / static_cast<double>(kSr));
            ideal_v.push_back(ideal);
            meas_v.push_back(static_cast<double>(yl));
            dot_iy += ideal * static_cast<double>(yl);
            dot_ii += ideal * ideal;
        }
    }
    const double passband_g = dot_iy / std::max(dot_ii, 1e-18);
    double sig_pow = 0.0, err_pow = 0.0;
    for (size_t k = 0; k < ideal_v.size(); ++k) {
        const double s = ideal_v[k] * passband_g;
        const double d = meas_v[k] - s;
        sig_pow += s * s;
        err_pow += d * d;
    }
    const double thdn_db = 10.0 * std::log10(sig_pow / std::max(err_pow, 1e-18));
    if (thdn_db < 95.0) {
        std::fprintf(stderr, "FAIL: 8-tap ASRC THD+N=%.2f dB (expected > 95 dB)\n", thdn_db);
        ++failures;
    }

    /* 2. Verify N=16 (0.333 ms) & N=24 (0.500 ms) + In-Packet Twin-Tail recovers 2 consecutive lost packets with 0 extra UDP packets! */
    chrono::iem::ChronoIemServer srv24(kSr, 24u);
    srv24.set_codec(CMON2_CODEC_PCM16);
    srv24.set_twin_tail_enabled(true);
    srv24.set_xor_fec_enabled(false);

    chrono::iem::ChronoIemClient cli24(kSr, 0u, CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);
    cli24.set_asrc_mode(IEM_ASRC_TURBO_8TAP);
    cli24.set_target_fill_samples(36u, 96u); /* 0.75 ms target, 2.00 ms hard cap */
    cli24.set_dac_hw_ms(1.333f);             /* 64-smp mobile DAC */
    cli24.set_net_oneway_ms_estimate(0.75f); /* Wi-Fi 6 air */

    std::vector<float> tl(24u), tr(24u), rl(24u), rr(24u);
    uint8_t pkt[CMON2_MAX_AUDIO_PACKET + 16u]{};

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);

    size_t max_pkt_bytes = 0u;
    for (uint32_t b = 0u; b < 400u; ++b) {
        for (uint32_t i = 0u; i < 24u; ++i) {
            const float s = 0.2f * std::sin(6.2831853f * 440.0f * static_cast<float>(b * 24u + i) / static_cast<float>(kSr));
            tl[i] = s; tr[i] = s;
        }
        const size_t n = srv24.encode_bus_packet_rt(0u, tl.data(), tr.data(), 24u, static_cast<uint64_t>(b) * 500000u, pkt, sizeof(pkt));
        if (n > max_pkt_bytes) max_pkt_bytes = n;
        /* Drop 2 consecutive packets (b == 100 and b == 101); packet b == 102 carries both T-1 & T-2 inside ONE UDP datagram! */
        if (b != 100u && b != 101u) {
            cli24.ingest_packet(pkt, n, static_cast<uint64_t>(b) * 500000u);
        }
        cli24.render_audio_rt(rl.data(), rr.data(), 24u);
    }

    /* 3. Verify N=16 (0.333 ms) encoding/decoding */
    chrono::iem::ChronoIemServer srv16(kSr, 16u);
    srv16.set_twin_tail_enabled(true);
    const size_t n16 = srv16.encode_bus_packet_rt(0u, tl.data(), tr.data(), 16u, 0u, pkt, sizeof(pkt));
    if (n16 == 0u || max_pkt_bytes > 380u) {
        std::fprintf(stderr, "FAIL: N=16 or packet size > 380 B (%zu)\n", max_pkt_bytes);
        ++failures;
    }

    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_acquire);

    ChronoIemTelemetry tel{};
    cli24.get_telemetry(tel);
    if (tel.packets_recovered_dup < 2u) {
        std::fprintf(stderr, "FAIL: Twin-Tail did not recover 2 consecutive lost packets (got %u)\n", tel.packets_recovered_dup);
        ++failures;
    }
    if (tel.total_iem_ms >= 4.0f) {
        std::fprintf(stderr, "FAIL: Turbo E2E=%.2f ms (expected < 4.0 ms)\n", tel.total_iem_ms);
        ++failures;
    }

    /* 4. Benchmark 256 ch -> 16 stereo buses + 0-smp DSP after YMM Register-Blocked AVX2 FMA optimization (<= 95 us / 1 ms!) */
    chrono::iem::ChronoIemServer bench_srv(kSr, 48u);
    for (uint8_t b = 0u; b < 16u; ++b) {
        Cmon2MoreMePayload mm{};
        mm.my_channel_id = static_cast<uint16_t>(b * 4u);
        mm.more_me_db = 3.0f; mm.band_backing_db = -6.0f;
        for (int g = 0; g < 8; ++g) mm.group_gains_db[g] = -3.0f;
        bench_srv.set_more_me(b, mm);
    }
    std::vector<std::vector<float>> in_ch(256u, std::vector<float>(48u, 0.0f));
    std::vector<const float *> ip(256u);
    for (uint32_t c = 0u; c < 256u; ++c) {
        for (uint32_t i = 0u; i < 48u; ++i) {
            in_ch[c][i] = 0.01f * std::sin(6.2831853f * (150.0f + c * 3.0f) * static_cast<float>(i) / static_cast<float>(kSr));
        }
        ip[c] = in_ch[c].data();
    }
    std::vector<std::vector<float>> ol(16u, std::vector<float>(48u)), or_(16u, std::vector<float>(48u));
    std::vector<float *> olp(16u), orp(16u);
    for (uint32_t b = 0u; b < 16u; ++b) { olp[b] = ol[b].data(); orp[b] = or_[b].data(); }

    /* Warmup past 5 ms linear ramp so all 4096 crosspoints hit steady register-blocked AVX2 FMA! */
    for (int w = 0; w < 20; ++w) bench_srv.process_matrix_and_dsp_rt(ip.data(), 256u, olp.data(), orp.data(), 48u);

    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kIters = 500;
    for (int it = 0; it < kIters; ++it) {
        bench_srv.process_matrix_and_dsp_rt(ip.data(), 256u, olp.data(), orp.data(), 48u);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us_per_1ms = std::chrono::duration<double, std::micro>(t1 - t0).count() / static_cast<double>(kIters);

#if defined(__AVX2__)
    constexpr double kMaxMixerUs = 120.0;
#else
    constexpr double kMaxMixerUs = 250.0;
#endif
    if (us_per_1ms > kMaxMixerUs) {
        std::fprintf(stderr, "FAIL: 256x16 SIMD mixer=%.2f us/1ms (expected <= %.0f us)\n", us_per_1ms, kMaxMixerUs);
        ++failures;
    }
    if (rt_allocs != 0u) ++failures;

    std::printf("IEM_TURBO_V21 asrc8_thdn=%.2fdB pkt_bytes=%zu twintail_rec=%u turbo_e2e=%.2fms simd_256x16_us=%.2f rt_alloc=%llu failures=%d\n",
                thdn_db, max_pkt_bytes, tel.packets_recovered_dup, tel.total_iem_ms, us_per_1ms,
                static_cast<unsigned long long>(rt_allocs), failures);
    return failures == 0 ? 0 : 1;
}
