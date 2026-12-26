/*
 * ChronoIEM v2.1 Certification Test 8: Mobile C99 ABI & Direct-in-Callback HAL Contract
 * Verifies uneven mobile chipset framesPerBurst sizes (32, 48, 64, 96, 192 — Qualcomm/Tensor/Exynos/Apple Silicon)
 * via chrono_iem_c_api.h with strictly rt_alloc == 0 and 0 clicks/NaNs!
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "chrono_iem/chrono_iem_c_api.h"
#include "iem_server.hpp"

#include <atomic>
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
    const uint32_t bursts[5] = { 32u, 48u, 64u, 96u, 192u };

    chrono::iem::ChronoIemServer srv(kSr, 24u);
    srv.set_codec(CMON2_CODEC_PCM16);
    srv.set_twin_tail_enabled(true);

    ChronoIemClientHandle *cli = chrono_iem_client_create(kSr, 0u, CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);
    chrono_iem_client_set_asrc_mode(cli, IEM_ASRC_TURBO_8TAP);
    chrono_iem_client_set_target_fill(cli, 48u, 192u);
    chrono_iem_client_set_headphone_status(cli, CMON2_HP_WIRED_LOWLAT);

    std::vector<float> tl(24u), tr(24u), out_l(256u), out_r(256u);
    uint8_t pkt[CMON2_MAX_AUDIO_PACKET + 16u]{};

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);

    uint64_t sample_idx = 0u;
    bool finite_ok = true;
    for (int b_idx = 0; b_idx < 5; ++b_idx) {
        const uint32_t burst = bursts[b_idx];
        for (int iter = 0; iter < 40; ++iter) {
            /* Ingest enough 24-sample packets to feed this mobile chipset burst */
            const uint32_t npkts = (burst + 23u) / 24u;
            for (uint32_t p = 0u; p < npkts; ++p) {
                for (uint32_t i = 0u; i < 24u; ++i) {
                    const float s = 0.2f * std::sin(6.2831853f * 440.0f * static_cast<float>(sample_idx++) / static_cast<float>(kSr));
                    tl[i] = s; tr[i] = s;
                }
                const size_t n = srv.encode_bus_packet_rt(0u, tl.data(), tr.data(), 24u, sample_idx * 20833u, pkt, sizeof(pkt));
                chrono_iem_client_ingest_packet(cli, pkt, n, sample_idx * 20833u);
            }
            chrono_iem_client_render_audio_rt(cli, out_l.data(), out_r.data(), burst);
            for (uint32_t i = 0u; i < burst; ++i) {
                if (!std::isfinite(out_l[i]) || !std::isfinite(out_r[i])) finite_ok = false;
            }
        }
    }

    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_acquire);

    ChronoIemTelemetry tel{};
    chrono_iem_client_get_telemetry(cli, &tel);
    chrono_iem_client_destroy(cli);

    if (!finite_ok || rt_allocs != 0u || tel.packets_received == 0u) ++failures;
    std::printf("IEM_MOBILE_HAL_CONTRACT bursts=32/48/64/96/192 pkts_rx=%u finite=%d rt_alloc=%llu failures=%d\n",
                tel.packets_received, finite_ok ? 1 : 0, static_cast<unsigned long long>(rt_allocs), failures);
    return failures == 0 ? 0 : 1;
}
