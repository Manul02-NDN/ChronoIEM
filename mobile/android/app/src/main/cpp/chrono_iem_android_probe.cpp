/*
 * ChronoIEM v2.1 — Live ARM64 Android AAudio Hardware Radio Probe
 * Cross-compiled with Android NDK (only libaaudio.so, libc.so, libm.so, libdl.so, liblog.so!)
 * Opens AAudio EXCLUSIVE LOW_LATENCY Direct-in-Callback, listens on UDP :50220 for CMON2 Turbo
 * Twin-Tail packets, and prints real hardware framesPerBurst, HW DAC latency, Air jitter & True E2E ms!
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "chrono_iem/chrono_iem_c_api.h"
#include "iem_android_aaudio.cpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv) {
    uint16_t port = CMON2_PORT_AUDIO_DEFAULT;
    int duration_sec = 20;
    if (argc >= 2) port = static_cast<uint16_t>(std::atoi(argv[1]));
    if (argc >= 3) duration_sec = std::atoi(argv[2]);

    ChronoIemClientHandle *client = chrono_iem_client_create(48000u, 0u, CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);
    chrono_iem_client_set_asrc_mode(client, IEM_ASRC_TURBO_8TAP);
    chrono_iem_client_set_target_fill(client, 36u, 96u); /* 0.75 ms target, 2.00 ms cap */

    chrono::iem::android::AndroidAaudioEngine aaudio;
    const bool aa_ok = aaudio.start(client, 48000);
    const int32_t burst = aa_ok ? aaudio.burst_frames : 0;
    const int32_t buf_sz = (aa_ok && aaudio.stream) ? AAudioStream_getBufferSizeInFrames(aaudio.stream) : 0;
    const int32_t sharing = (aa_ok && aaudio.stream) ? AAudioStream_getSharingMode(aaudio.stream) : -1;
    const int32_t perf = (aa_ok && aaudio.stream) ? AAudioStream_getPerformanceMode(aaudio.stream) : -1;

    std::printf("ANDROID_PROBE_READY port=%u dur=%ds aaudio_ok=%d sr=%d burst=%d buf_frames=%d sharing=%d perf=%d\n",
                port, duration_sec, aa_ok ? 1 : 0, aaudio.sample_rate, burst, buf_sz, sharing, perf);
    std::fflush(stdout);

    int sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int reuse = 1;
    ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct timeval tv{};
    tv.tv_sec = 0; tv.tv_usec = 200000; /* 200 ms poll timeout */
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        std::fprintf(stderr, "ANDROID_PROBE_ERR bind port %u failed\n", port);
        if (aa_ok) aaudio.stop();
        chrono_iem_client_destroy(client);
        return 1;
    }

    uint8_t buf[512];
    const auto t_end = std::chrono::steady_clock::now() + std::chrono::seconds(duration_sec);
    uint64_t rx_udp = 0u;
    while (std::chrono::steady_clock::now() < t_end) {
        const ssize_t n = ::recvfrom(sock, buf, sizeof(buf), 0, nullptr, nullptr);
        if (n > 0) {
            ++rx_udp;
            const uint64_t now_ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            chrono_iem_client_ingest_packet(client, buf, static_cast<size_t>(n), now_ns);
        }
    }

    const int32_t xruns = (aa_ok && aaudio.stream) ? AAudioStream_getXRunCount(aaudio.stream) : -1;
    const float hw_dac_ms = aaudio.hw_dac_latency_ms.load(std::memory_order_relaxed);
    ChronoIemTelemetry tel{};
    chrono_iem_client_get_telemetry(client, &tel);

    std::printf("ANDROID_PROBE_RESULT rx_udp=%llu pkts_rx=%u twintail_rec=%u fec_rec=%u plc=%u burst=%d buf_frames=%d hw_dac_ms=%.2f playout_ms=%.2f frame_ms=%.2f total_e2e_ms=%.2f xruns=%d\n",
                static_cast<unsigned long long>(rx_udp), tel.packets_received,
                tel.packets_recovered_dup, tel.packets_recovered_fec, tel.packets_plc_concealed,
                burst, buf_sz, hw_dac_ms, tel.jitter_buf_ms, tel.frame_ms, tel.total_iem_ms, xruns);
    std::fflush(stdout);

    ::close(sock);
    if (aa_ok) aaudio.stop();
    chrono_iem_client_destroy(client);
    return 0;
}
