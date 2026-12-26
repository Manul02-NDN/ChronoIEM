/*
 * ChronoIEM v2.4.0 Test 13: Talent PTT Talkback Return (Phone -> Engineer PFL)
 * 100% Sovereign MIT License. Zero third-party dependencies.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 * Verifies:
 *   - Simultaneous PTT Talkback from Bus 1 and Bus 4 via ULAC-IEM-ADPCM + HMAC-SHA256-64
 *   - Clean summing onto engineer_pfl_talkback_out[L/R] (SNR > 35 dB)
 *   - active_talent_talkers_mask == (1 << 1) | (1 << 4)
 *   - Blocked cleanly when allow_talent_talkback == false
 *   - Strictly rt_alloc == 0 on both client mic encode and server PFL render!
 */
#include "chrono_iem/chrono_iem_c_api.h"
#include "iem_client.hpp"
#include "iem_server.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

namespace {
std::atomic<bool>   g_arm{false};
std::atomic<size_t> g_allocs{0u};
}

void *operator new(std::size_t n) {
    if (g_arm.load(std::memory_order_relaxed)) g_allocs.fetch_add(1u, std::memory_order_relaxed);
    if (void *p = std::malloc(n ? n : 1u)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    int fails = 0;
    chrono::iem::ChronoIemServer srv(48000u, 24u);
    const uint8_t key1[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    const uint8_t key4[16] = { 41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56 };
    srv.set_bus_key(1u, key1);
    srv.set_bus_key(4u, key4);
    srv.set_allow_talent_talkback(true);

    ChronoIemClientHandle *c1 = chrono_iem_client_create(48000u, 1u, CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);
    ChronoIemClientHandle *c4 = chrono_iem_client_create(48000u, 4u, CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);
    chrono_iem_client_set_ptt_talkback(c1, 1);
    chrono_iem_client_set_ptt_talkback(c4, 1);

    constexpr uint32_t kBlk = 96u; /* 2.0 ms @ 48 kHz */
    constexpr double kTwoPi = 6.28318530717958647692;
    float mic1[kBlk]{}, mic4[kBlk]{};
    float pfl_l[kBlk]{}, pfl_r[kBlk]{};
    uint8_t pkt1[256]{}, pkt4[256]{};
    std::vector<float> captured;
    captured.reserve(40u * kBlk);

    g_allocs.store(0u);
    g_arm.store(true);
    uint16_t observed_mask = 0u;
    for (int b = 0; b < 32; ++b) {
        for (uint32_t i = 0u; i < kBlk; ++i) {
            const double t = static_cast<double>(b * kBlk + i) / 48000.0;
            mic1[i] = 0.25f * static_cast<float>(std::sin(kTwoPi * 600.0 * t));
            mic4[i] = 0.25f * static_cast<float>(std::sin(kTwoPi * 1000.0 * t));
        }
        const int n1 = chrono_iem_client_push_talkback_mic(c1, mic1, kBlk, key1, pkt1, sizeof(pkt1));
        const int n4 = chrono_iem_client_push_talkback_mic(c4, mic4, kBlk, key4, pkt4, sizeof(pkt4));
        if (n1 <= 0 || n4 <= 0) { ++fails; break; }
        if (!srv.handle_control_packet(pkt1, static_cast<size_t>(n1), 0x0100007Fu, 51001u, uint64_t(b) * 2000000ULL)) ++fails;
        if (!srv.handle_control_packet(pkt4, static_cast<size_t>(n4), 0x0100007Fu, 51004u, uint64_t(b) * 2000000ULL)) ++fails;
        srv.render_engineer_pfl_talkback_rt(pfl_l, pfl_r, kBlk);
        observed_mask |= srv.active_talent_talkers_mask();
        for (uint32_t i = 0u; i < kBlk; ++i) {
            if (captured.size() < captured.capacity()) captured.push_back(pfl_l[i]);
        }
    }
    /* Verify engineer mute switch (allow_talent_talkback == false) blocks incoming PTT */
    srv.set_allow_talent_talkback(false);
    const int nb = chrono_iem_client_push_talkback_mic(c1, mic1, kBlk, key1, pkt1, sizeof(pkt1));
    const bool blocked_ok = (nb > 0) && !srv.handle_control_packet(pkt1, static_cast<size_t>(nb), 0x0100007Fu, 51001u, 99999999ULL);
    g_arm.store(false);
    const size_t rt_allocs = g_allocs.load();

    const uint16_t exp_mask = static_cast<uint16_t>((1u << 1u) | (1u << 4u));
    if (observed_mask != exp_mask) { std::fprintf(stderr, "FAIL: mask=0x%04x expected=0x%04x\n", observed_mask, exp_mask); ++fails; }
    if (!blocked_ok) { std::fprintf(stderr, "FAIL: allow_talent_talkback=false did not block PTT\n"); ++fails; }
    if (rt_allocs != 0u) { std::fprintf(stderr, "FAIL: rt_alloc=%zu\n", rt_allocs); ++fails; }

    /* Measure two-tone SNR (600 Hz + 1000 Hz) after gate/HPF settling */
    const size_t s0 = 1024u, s1 = std::min<size_t>(captured.size(), s0 + 1920u);
    double sig_pwr = 0.0, tot_pwr = 0.0;
    const double N = static_cast<double>(s1 - s0);
    for (double f : { 600.0, 1000.0 }) {
        double sc = 0.0, ss = 0.0;
        for (size_t i = s0; i < s1; ++i) {
            const double ph = kTwoPi * f * static_cast<double>(i) / 48000.0;
            sc += captured[i] * std::cos(ph);
            ss += captured[i] * std::sin(ph);
        }
        const double ac = (2.0 / N) * sc, as = (2.0 / N) * ss;
        sig_pwr += 0.5 * (ac * ac + as * as);
    }
    for (size_t i = s0; i < s1; ++i) tot_pwr += double(captured[i]) * double(captured[i]);
    tot_pwr /= N;
    const double snr_db = 10.0 * std::log10(sig_pwr / std::max(1e-12, tot_pwr - sig_pwr));
    if (snr_db < 35.0) { std::fprintf(stderr, "FAIL: Talkback ADPCM SNR=%.2f dB (< 35.0 dB)\n", snr_db); ++fails; }

    chrono_iem_client_destroy(c1);
    chrono_iem_client_destroy(c4);

    std::printf("TEST_IEM_TALENT_PTT_TALKBACK_RETURN %s | mask=0x%04x | snr=%.2f dB | blocked=%d | rt_alloc=%zu\n",
                fails == 0 ? "PASS" : "FAIL", observed_mask, snr_db, blocked_ok ? 1 : 0, rt_allocs);
    return fails == 0 ? 0 : 1;
}
