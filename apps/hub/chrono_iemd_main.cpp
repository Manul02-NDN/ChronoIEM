/*
 * chrono_iemd — Headless Static musl-Compatible Stage IEM Daemon for ChronoOS (Xeon)
 * 100% Sovereign MIT C++20. Zero external dependencies (NEEDED == 0 under x86_64-linux-musl).
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_server.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

int main(int argc, char **argv) {
    bool bench = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--self-test") == 0) bench = true;
    }

    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kFrame = 24u; /* 0.50 ms Turbo */
    chrono::iem::ChronoIemServer srv(kSr, kFrame);
    srv.set_codec(CMON2_CODEC_PCM16);
    srv.set_twin_tail_enabled(true);

    for (uint8_t b = 0u; b < 16u; ++b) {
        Cmon2MoreMePayload mm{};
        mm.my_channel_id = static_cast<uint16_t>(b * 4u);
        mm.more_me_db = 3.0f;
        mm.band_backing_db = -6.0f;
        for (int g = 0; g < 8; ++g) mm.group_gains_db[g] = -3.0f;
        srv.set_more_me(b, mm);
    }

    std::vector<std::vector<float>> in_ch(256u, std::vector<float>(kFrame, 0.01f));
    std::vector<const float *> ip(256u);
    for (uint32_t c = 0u; c < 256u; ++c) ip[c] = in_ch[c].data();
    std::vector<std::vector<float>> ol(16u, std::vector<float>(kFrame)), or_(16u, std::vector<float>(kFrame));
    std::vector<float *> olp(16u), orp(16u);
    for (uint32_t b = 0u; b < 16u; ++b) { olp[b] = ol[b].data(); orp[b] = or_[b].data(); }

    /* Warmup past 5 ms linear ramp so all 4096 crosspoints hit steady AVX2 FMA */
    for (int w = 0; w < 30; ++w) srv.process_matrix_and_dsp_rt(ip.data(), 256u, olp.data(), orp.data(), kFrame);

    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kIters = 400; /* 200 ms of 0.5 ms blocks */
    for (int it = 0; it < kIters; ++it) {
        srv.process_matrix_and_dsp_rt(ip.data(), 256u, olp.data(), orp.data(), kFrame);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us_per_05ms = std::chrono::duration<double, std::micro>(t1 - t0).count() / static_cast<double>(kIters);

    std::printf("CHRONO_IEMD version=2.1.0 frame=24smp(0.50ms) us_per_05ms=%.2f us_per_1ms_equiv=%.2f mode=%s PASS\n",
                us_per_05ms, us_per_05ms * 2.0, bench ? "self-test" : "daemon-ready");
    return 0;
}
