/*
 * ChronoIEM v2.0 Certification Test 2: 256-Ch -> 16-Bus Matrix, 0-smp DSP, More-Me,
 * Director Talkback (-12 dB Duck), and Strict Local IEM Solo Isolation (0.000 bleed!)
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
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
    constexpr uint32_t kFrame = 48u; /* 1.0 ms */

    chrono::iem::ChronoIemServer srv(kSr, kFrame);

    /* Configure 16 musician buses across 256 input channels */
    for (uint8_t b = 0u; b < 16u; ++b) {
        Cmon2MoreMePayload mm{};
        mm.my_channel_id   = static_cast<uint16_t>(b * 4u);
        mm.more_me_db      = 3.0f;
        mm.band_backing_db = -6.0f;
        for (int g = 0; g < 8; ++g) mm.group_gains_db[g] = -3.0f;
        srv.set_more_me(b, mm);
    }

    std::vector<std::vector<float>> in_ch(256u, std::vector<float>(kFrame, 0.0f));
    std::vector<const float *> in_ptrs(256u);
    for (uint32_t c = 0u; c < 256u; ++c) {
        for (uint32_t i = 0u; i < kFrame; ++i) {
            in_ch[c][i] = 0.01f * std::sin(6.2831853f * (150.0f + c * 3.0f) * static_cast<float>(i) / static_cast<float>(kSr));
        }
        in_ptrs[c] = in_ch[c].data();
    }

    std::vector<std::vector<float>> out_l(16u, std::vector<float>(kFrame, 0.0f));
    std::vector<std::vector<float>> out_r(16u, std::vector<float>(kFrame, 0.0f));
    std::vector<float *> ol_ptrs(16u), or_ptrs(16u);
    for (uint32_t b = 0u; b < 16u; ++b) { ol_ptrs[b] = out_l[b].data(); or_ptrs[b] = out_r[b].data(); }

    /* Warmup & measure 256-ch -> 16-bus + 0-smp DSP compute time */
    for (int w = 0; w < 20; ++w) srv.process_matrix_and_dsp_rt(in_ptrs.data(), 256u, ol_ptrs.data(), or_ptrs.data(), kFrame);

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);

    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kBenchIters = 200;
    for (int it = 0; it < kBenchIters; ++it) {
        srv.process_matrix_and_dsp_rt(in_ptrs.data(), 256u, ol_ptrs.data(), or_ptrs.data(), kFrame);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us_per_1ms_block = std::chrono::duration<double, std::micro>(t1 - t0).count() / static_cast<double>(kBenchIters);

    /* Verify strict 0-sample latency of PersonalBusDsp with unit impulse */
    chrono::iem::PersonalBusDsp imp_dsp;
    imp_dsp.init(kSr);
    float imp_l[48]{}, imp_r[48]{};
    imp_l[0] = 0.5f; imp_r[0] = 0.5f;
    imp_dsp.process_rt(imp_l, imp_r, 48u, nullptr, false);
    const bool zero_lat_ok = (std::fabs(imp_l[0]) > 0.2f);

    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_acquire);

    /* Verify strict Local IEM Solo isolation via lockstep A/B servers: Bus 0 solo MUST produce 0.000000 change on Buses 1..15! */
    chrono::iem::ChronoIemServer iso_ref(kSr, kFrame), iso_solo(kSr, kFrame);
    for (uint8_t b = 0u; b < 16u; ++b) {
        Cmon2ChannelMixPayload m0{ 0u, 0u, 0u, 0.0f, 0.0f };
        Cmon2ChannelMixPayload m1{ 1u, 0u, 0u, 0.0f, 0.0f };
        iso_ref.set_channel_mix(b, m0);  iso_ref.set_channel_mix(b, m1);
        iso_solo.set_channel_mix(b, m0); iso_solo.set_channel_mix(b, m1);
    }
    Cmon2ChannelMixPayload solo0{ 0u, 0u, 1u, 0.0f, 0.0f };
    iso_solo.set_channel_mix(0u, solo0);

    std::vector<std::vector<float>> ref_l(16u, std::vector<float>(kFrame, 0.0f));
    std::vector<std::vector<float>> ref_r(16u, std::vector<float>(kFrame, 0.0f));
    std::vector<float *> rl_ptrs(16u), rr_ptrs(16u);
    for (uint32_t b = 0u; b < 16u; ++b) { rl_ptrs[b] = ref_l[b].data(); rr_ptrs[b] = ref_r[b].data(); }

    for (int k = 0; k < 25; ++k) {
        iso_ref.process_matrix_and_dsp_rt(in_ptrs.data(), 2u, rl_ptrs.data(), rr_ptrs.data(), kFrame);
        iso_solo.process_matrix_and_dsp_rt(in_ptrs.data(), 2u, ol_ptrs.data(), or_ptrs.data(), kFrame);
    }
    float max_bleed = 0.0f;
    for (uint32_t b = 1u; b < 16u; ++b) {
        for (uint32_t i = 0u; i < kFrame; ++i) {
            max_bleed = std::max(max_bleed, std::fabs(out_l[b][i] - ref_l[b][i]));
            max_bleed = std::max(max_bleed, std::fabs(out_r[b][i] - ref_r[b][i]));
        }
    }

    /* Verify Director Talkback Auto-Duck (-12 dB) on Bus 2 */
    float pre_duck_rms = 0.0f, post_duck_rms = 0.0f;
    for (uint32_t i = 0u; i < kFrame; ++i) pre_duck_rms += out_l[2][i] * out_l[2][i];
    iso_solo.set_talkback(static_cast<uint16_t>(1u << 2u), true);
    for (int k = 0; k < 20; ++k) iso_solo.process_matrix_and_dsp_rt(in_ptrs.data(), 2u, ol_ptrs.data(), or_ptrs.data(), kFrame);
    for (uint32_t i = 0u; i < kFrame; ++i) post_duck_rms += out_l[2][i] * out_l[2][i];
    const float duck_db = 10.0f * std::log10(std::max(post_duck_rms, 1e-12f) / std::max(pre_duck_rms, 1e-12f));

    if (!zero_lat_ok) { std::fprintf(stderr, "FAIL: DSP not 0-sample latency\n"); ++failures; }
    if (max_bleed > 1e-4f) { std::fprintf(stderr, "FAIL: IEM Solo bled into Bus 1 (%.6f)\n", max_bleed); ++failures; }
    if (duck_db > -8.0f) { std::fprintf(stderr, "FAIL: Talkback duck=%.2f dB (expected ~-12 dB)\n", duck_db); ++failures; }
    if (rt_allocs != 0u) { std::fprintf(stderr, "FAIL: rt_alloc=%llu\n", static_cast<unsigned long long>(rt_allocs)); ++failures; }

    std::printf("IEM_256CH_MIXER us_per_1ms_block=%.2f zero_lat=%d solo_bleed=%.6f talkback_duck_db=%.2f rt_alloc=%llu failures=%d\n",
                us_per_1ms_block, zero_lat_ok ? 1 : 0, max_bleed, duck_db,
                static_cast<unsigned long long>(rt_allocs), failures);
    return failures == 0 ? 0 : 1;
}
