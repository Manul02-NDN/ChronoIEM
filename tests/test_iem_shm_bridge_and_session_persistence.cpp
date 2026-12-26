/*
 * Test 9: Studio SHM Bridge (256-ch Read-Only, max_err == 0, rt_alloc == 0) & .iemshow Session Persistence
 * 100% Sovereign MIT C++20. Zero external libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_shm_bridge.hpp"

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

void operator delete(void *p) noexcept {
    std::free(p);
}

void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}

int main() {
    using namespace chrono::iem;
    using namespace chrono::iem::hub;

#ifdef _WIN32
    /* 1. 256-ch Shared Memory Bridge (Producer -> Read-Only Consumer, max_err == 0, rt_alloc == 0) */
    ChronoIemShmBridge prod, cons;
    const std::wstring seg_name = L"Local\\ChronoIEM_Input256_Test_v2";
    if (!prod.open_producer(seg_name, 48000u, 24u)) {
        std::fprintf(stderr, "FAIL: open_producer failed\n");
        return 1;
    }
    if (!cons.open_readonly(seg_name) || !cons.is_cim2_native()) {
        std::fprintf(stderr, "FAIL: open_readonly failed\n");
        return 1;
    }

    std::vector<std::vector<float>> tx_buf(CMON2_MAX_CHANNELS, std::vector<float>(24u, 0.0f));
    std::vector<std::vector<float>> rx_buf(CMON2_MAX_CHANNELS, std::vector<float>(24u, 0.0f));
    std::vector<const float *> tx_ptrs(CMON2_MAX_CHANNELS);
    std::vector<float *> rx_ptrs(CMON2_MAX_CHANNELS);
    for (uint32_t c = 0u; c < CMON2_MAX_CHANNELS; ++c) {
        tx_ptrs[c] = tx_buf[c].data();
        rx_ptrs[c] = rx_buf[c].data();
    }

    float max_err = 0.0f;
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);

    for (uint32_t blk = 0u; blk < 200u; ++blk) {
        for (uint32_t c = 0u; c < CMON2_MAX_CHANNELS; ++c) {
            for (uint32_t i = 0u; i < 24u; ++i) {
                tx_buf[c][i] = std::sin(0.01f * static_cast<float>(blk * 24u + i + c));
            }
        }
        if (!prod.write_block_rt(tx_ptrs.data(), CMON2_MAX_CHANNELS, 24u)) {
            g_rt_guard.store(false, std::memory_order_release);
            std::fprintf(stderr, "FAIL: write_block_rt failed at blk=%u\n", blk);
            return 1;
        }
        if (!cons.read_block_rt(rx_ptrs.data(), CMON2_MAX_CHANNELS, 24u)) {
            g_rt_guard.store(false, std::memory_order_release);
            std::fprintf(stderr, "FAIL: read_block_rt failed at blk=%u\n", blk);
            return 1;
        }
        for (uint32_t c = 0u; c < CMON2_MAX_CHANNELS; ++c) {
            for (uint32_t i = 0u; i < 24u; ++i) {
                const float err = std::fabs(tx_buf[c][i] - rx_buf[c][i]);
                if (err > max_err) max_err = err;
            }
        }
    }

    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_relaxed);
    prod.close();
    cons.close();

    if (max_err != 0.0f || rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL: SHM bridge max_err=%.9f rt_alloc=%llu\n",
                     max_err, static_cast<unsigned long long>(rt_allocs));
        return 1;
    }
#endif

    /* 2. .iemshow Persistent Session Round-Trip for all 16 Musician Buses */
    IemShowState show;
    show.show_name = "Main Stage Live Festival 2026";
    for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
        show.buses[b].name = "Musician_" + std::to_string(b + 1u);
        show.buses[b].more_me.my_channel_id = static_cast<uint16_t>(b * 2u);
        show.buses[b].more_me.more_me_db = 3.5f - 0.1f * static_cast<float>(b);
        show.buses[b].more_me.band_backing_db = -4.5f;
        show.buses[b].dsp.hpf_hz = 80.0f + 5.0f * static_cast<float>(b);
        show.buses[b].dsp.eq_gain_db[2] = 2.0f;
        show.buses[b].dsp.limiter_ceiling_db = -1.5f;
        show.buses[b].dsp.room_mix = 0.12f;
        show.buses[b].sends.push_back(IemBusSendEntry{ static_cast<uint16_t>(b), -2.5f, -0.25f, 0u });
        show.buses[b].sends.push_back(IemBusSendEntry{ static_cast<uint16_t>(b + 16u), -6.0f, 0.50f, 0u });
    }

    const std::string tmp_path = "test_stage_session.iemshow";
    if (!show.save_iemshow(tmp_path)) {
        std::fprintf(stderr, "FAIL: save_iemshow failed\n");
        return 1;
    }

    IemShowState loaded;
    if (!loaded.load_iemshow(tmp_path)) {
        std::fprintf(stderr, "FAIL: load_iemshow failed\n");
        return 1;
    }
    std::remove(tmp_path.c_str());

    if (loaded.show_name != show.show_name) {
        std::fprintf(stderr, "FAIL: show_name mismatch\n");
        return 1;
    }
    for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
        if (loaded.buses[b].name != show.buses[b].name ||
            loaded.buses[b].more_me.my_channel_id != show.buses[b].more_me.my_channel_id ||
            std::fabs(loaded.buses[b].more_me.more_me_db - show.buses[b].more_me.more_me_db) > 1e-4f ||
            std::fabs(loaded.buses[b].dsp.hpf_hz - show.buses[b].dsp.hpf_hz) > 1e-4f ||
            loaded.buses[b].sends.size() != 2u) {
            std::fprintf(stderr, "FAIL: bus %u round-trip mismatch\n", b);
            return 1;
        }
    }

    ChronoIemServer srv(48000u, 24u);
    loaded.apply_to_server(srv);
    if (std::fabs(srv.bus_dsp(0u).cfg.limiter_ceiling_db - (-1.5f)) > 1e-4f) {
        std::fprintf(stderr, "FAIL: apply_to_server DSP mismatch\n");
        return 1;
    }

    std::printf("[PASS] test_iem_shm_bridge_and_session_persistence: 256-ch SHM max_err=0.0 rt_alloc=0 | 16-bus .iemshow round-trip PASS\n");
    return 0;
}
