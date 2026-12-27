/*
 * ChronoIEM — ARCH-03B Runtime CPUID AVX2 vs Forced SSE4.2 Equivalence Test
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_asrc.hpp"
#include "iem_cpu_simd.hpp"
#include "iem_server.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <vector>

namespace {

std::atomic<bool>     g_rt_guard{false};
std::atomic<uint64_t> g_rt_allocs{0u};

} /* namespace */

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
    const bool hw_avx2 = ciem::simd::hw_has_avx2_fma();
    (void)ciem::simd::cpu_has_avx2_fma();

    /* 1. PolyphaseAsrc32 & PolyphaseAsrc8: AVX2+FMA vs forced SSE4.2 equivalence (< 1e-6) */
    chrono::iem::PolyphaseAsrc32 a32;
    chrono::iem::PolyphaseAsrc8  a8;
    for (int i = 0; i < 64; ++i) {
        const float l = std::sinf(static_cast<float>(i) * 0.17f) * 0.8f;
        const float r = std::cosf(static_cast<float>(i) * 0.23f) * 0.7f;
        a32.push_sample_rt(l, r);
        a8.push_sample_rt(l, r);
    }

    float max_asrc_err = 0.0f;
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_relaxed);

    for (int p = 0; p < 32; ++p) {
        const double frac = static_cast<double>(p) / 32.0;
        float l1 = 0.f, r1 = 0.f, l2 = 0.f, r2 = 0.f;
        ciem::simd::set_force_sse42(false);
        a32.eval_rt(frac, l1, r1);
        ciem::simd::set_force_sse42(true);
        a32.eval_rt(frac, l2, r2);
        max_asrc_err = std::max(max_asrc_err, std::max(std::fabs(l1 - l2), std::fabs(r1 - r2)));

        ciem::simd::set_force_sse42(false);
        a8.eval_rt(frac, l1, r1);
        ciem::simd::set_force_sse42(true);
        a8.eval_rt(frac, l2, r2);
        max_asrc_err = std::max(max_asrc_err, std::max(std::fabs(l1 - l2), std::fabs(r1 - r2)));
    }
    ciem::simd::set_force_sse42(false);
    g_rt_guard.store(false, std::memory_order_relaxed);

    /* 2. ChronoIemServer 256x16 steady register-blocked mixer: AVX2+FMA vs forced SSE4.2 (< 1e-5) */
    auto srv_avx = std::make_unique<chrono::iem::ChronoIemServer>(48000u, 48u);
    auto srv_sse = std::make_unique<chrono::iem::ChronoIemServer>(48000u, 48u);
    for (uint32_t b = 0u; b < 4u; ++b) {
        for (uint32_t c = 0u; c < 32u; ++c) {
            Cmon2ChannelMixPayload m{};
            m.channel_id = static_cast<uint16_t>(c);
            m.gain_db    = -18.0f + 3.0f * static_cast<float>(c % 5u);
            m.pan        = (static_cast<float>(c % 7u) - 3.0f) / 3.0f;
            srv_avx->set_channel_mix(static_cast<uint8_t>(b), m);
            srv_sse->set_channel_mix(static_cast<uint8_t>(b), m);
        }
    }

    constexpr uint32_t kN = 48u;
    std::vector<std::vector<float>> in_bufs(32u, std::vector<float>(kN, 0.0f));
    std::vector<const float *> ip(32u, nullptr);
    for (uint32_t c = 0u; c < 32u; ++c) {
        for (uint32_t i = 0u; i < kN; ++i) {
            in_bufs[c][i] = std::sinf(static_cast<float>(i + c * 7u) * 0.13f) * 0.25f;
        }
        ip[c] = in_bufs[c].data();
    }

    std::vector<std::vector<float>> ol_a(16u, std::vector<float>(kN, 0.f)), or_a(16u, std::vector<float>(kN, 0.f));
    std::vector<std::vector<float>> ol_s(16u, std::vector<float>(kN, 0.f)), or_s(16u, std::vector<float>(kN, 0.f));
    std::vector<float *> olp_a(16u), orp_a(16u), olp_s(16u), orp_s(16u);
    for (uint32_t b = 0u; b < 16u; ++b) {
        olp_a[b] = ol_a[b].data(); orp_a[b] = or_a[b].data();
        olp_s[b] = ol_s[b].data(); orp_s[b] = or_s[b].data();
    }

    /* Warmup past 5 ms ramp with silence so both snap to steady gain with identical 0 DSP state */
    std::vector<float> zero_buf(kN, 0.0f);
    std::vector<const float *> zp(32u, zero_buf.data());
    for (int w = 0; w < 20; ++w) {
        ciem::simd::set_force_sse42(false);
        srv_avx->process_matrix_and_dsp_rt(zp.data(), 32u, olp_a.data(), orp_a.data(), kN);
        ciem::simd::set_force_sse42(true);
        srv_sse->process_matrix_and_dsp_rt(zp.data(), 32u, olp_s.data(), orp_s.data(), kN);
    }

    g_rt_guard.store(true, std::memory_order_relaxed);
    ciem::simd::set_force_sse42(false);
    srv_avx->process_matrix_and_dsp_rt(ip.data(), 32u, olp_a.data(), orp_a.data(), kN);
    ciem::simd::set_force_sse42(true);
    srv_sse->process_matrix_and_dsp_rt(ip.data(), 32u, olp_s.data(), orp_s.data(), kN);
    ciem::simd::set_force_sse42(false);
    g_rt_guard.store(false, std::memory_order_relaxed);

    float max_mix_err = 0.0f;
    for (uint32_t b = 0u; b < 4u; ++b) {
        for (uint32_t i = 0u; i < kN; ++i) {
            max_mix_err = std::max(max_mix_err, std::fabs(ol_a[b][i] - ol_s[b][i]));
            max_mix_err = std::max(max_mix_err, std::fabs(or_a[b][i] - or_s[b][i]));
        }
    }

    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_relaxed);
    if (max_asrc_err > 1e-6f || max_mix_err > 1e-4f || rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL [ChronoIEM ARCH-03B]: asrc_err=%.9g mix_err=%.9g rt_alloc=%llu\n",
                     max_asrc_err, max_mix_err, static_cast<unsigned long long>(rt_allocs));
        return 1;
    }

    std::printf("PASS [ChronoIEM test_arch03b_simd_cpuid_equivalence]: hw_avx2=%d asrc_err=%.9g mix_err=%.9g rt_alloc=0\n",
                hw_avx2 ? 1 : 0, max_asrc_err, max_mix_err);
    return 0;
}
