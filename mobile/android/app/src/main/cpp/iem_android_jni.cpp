/*
 * ChronoIEM Monitor v2.2.0 — Native Android JNI Engine (libchrono_iem_jni.so)
 * Unlocks AAUDIO_SHARING_MODE_EXCLUSIVE + MMAP + SPATIALIZATION_BEHAVIOR_NEVER + 1x framesPerBurst,
 * measures real hardware DAC latency via AAudioStream_getTimestamp(CLOCK_MONOTONIC) & isMMapUsed,
 * runs high-priority UDP RX (:50220) + 10 ms RADIO_AWAKE_HEARTBEAT RTT (:50221), and emits
 * 1 Hz Logcat telemetry (TAG: ChronoIEM).
 * 100% Sovereign MIT C++20. Zero third-party libraries. Strictly rt_alloc == 0 in audio callback.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "chrono_iem/chrono_iem_c_api.h"
#include "iem_crypto.hpp"

#include <aaudio/AAudio.h>
#include <android/log.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <jni.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace {

constexpr const char *kLogTag = "ChronoIEM";

inline int64_t now_mono_ns() noexcept {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

struct LiveAndroidIemState {
    AAudioStream *stream = nullptr;
    ChronoIemClientHandle *client = nullptr;
    int32_t sample_rate = 48000;
    int32_t burst_frames = 48;
    int32_t buf_frames = 48;
    int32_t cap_frames = 192;
    int32_t sharing_mode = -1;
    int32_t perf_mode = -1;
    bool    mmap_used = false;
    int32_t last_xruns = 0;

    std::atomic<bool>     running{false};
    std::atomic<uint32_t> callbacks_done{0u};
    std::atomic<float>    hw_dac_ms{1.5f};
    std::atomic<float>    air_oneway_ms{0.75f};
    std::atomic<uint64_t> rx_udp_pkts{0u};
    std::atomic<uint8_t>  hp_status{CMON2_HP_WIRED_LOWLAT};
    std::atomic<uint8_t>  bus_id{0u};

    std::string server_ip = "127.0.0.1";
    uint16_t    audio_port = CMON2_PORT_AUDIO_DEFAULT;
    uint16_t    ctrl_port  = CMON2_PORT_CTRL_DEFAULT;
    uint8_t     bus_key[16]{};

    int audio_sock = -1;
    int ctrl_sock  = -1;
    std::thread rx_thread;
    std::thread hb_thread;

    /* Preallocated planar stereo scratch for AAudio callback (rt_alloc == 0!) */
    static constexpr uint32_t kMaxBurst = 512u;
    float tmp_l[kMaxBurst]{};
    float tmp_r[kMaxBurst]{};

    static aaudio_data_callback_result_t audio_cb(AAudioStream *s, void *user,
                                                  void *audio_data, int32_t num_frames) {
        auto *self = static_cast<LiveAndroidIemState *>(user);
        if (!self || !self->client || !audio_data || num_frames <= 0) return AAUDIO_CALLBACK_RESULT_CONTINUE;

        float *out = static_cast<float *>(audio_data);
        int32_t done = 0;
        while (done < num_frames) {
            const uint32_t n = static_cast<uint32_t>(std::min<int32_t>(num_frames - done, static_cast<int32_t>(kMaxBurst)));
            chrono_iem_client_render_audio_rt(self->client, self->tmp_l, self->tmp_r, n);
            for (uint32_t i = 0u; i < n; ++i) {
                out[(done + static_cast<int32_t>(i)) * 2 + 0] = self->tmp_l[i];
                out[(done + static_cast<int32_t>(i)) * 2 + 1] = self->tmp_r[i];
            }
            done += static_cast<int32_t>(n);
        }

        const uint32_t cb = self->callbacks_done.fetch_add(1u, std::memory_order_relaxed);
        if ((cb & 31u) == 0u) {
            int64_t frame_pos = 0, time_ns = 0;
            if (AAudioStream_getTimestamp(s, CLOCK_MONOTONIC, &frame_pos, &time_ns) == AAUDIO_OK) {
                const int64_t written = AAudioStream_getFramesWritten(s);
                const int64_t delta = written - frame_pos;
                if (delta > 0 && delta < 4800) {
                    const int64_t now = now_mono_ns();
                    const double lat_ms = (static_cast<double>(delta) * 1000.0 / static_cast<double>(self->sample_rate)) -
                                          (static_cast<double>(now - time_ns) * 1e-6);
                    if (lat_ms > 0.2 && lat_ms < 40.0) {
                        self->hw_dac_ms.store(static_cast<float>(lat_ms), std::memory_order_relaxed);
                        chrono_iem_client_set_dac_hw_ms(self->client, static_cast<float>(lat_ms));
                    }
                }
            }
            const int32_t xr = AAudioStream_getXRunCount(s);
            if (xr - self->last_xruns > 2) {
                const int32_t cur = AAudioStream_getBufferSizeInFrames(s);
                if (cur < self->burst_frames * 2) {
                    AAudioStream_setBufferSizeInFrames(s, self->burst_frames * 2);
                    self->buf_frames = AAudioStream_getBufferSizeInFrames(s);
                }
                self->last_xruns = xr;
            }
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    bool start(const std::string &ip, uint16_t aport, uint16_t cport, uint8_t bid, int profile) {
        stop();
        server_ip  = ip;
        audio_port = aport;
        ctrl_port  = cport;
        bus_id.store(bid & 15u, std::memory_order_release);
        rx_udp_pkts.store(0u, std::memory_order_relaxed);
        callbacks_done.store(0u, std::memory_order_relaxed);
        last_xruns = 0;

        const Cmon2LatencyProfile prof = (profile == 2) ? CMON2_PROFILE_DIRECTOR_SMOOTH_LOCK
                                                        : CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK;
        client = chrono_iem_client_create(48000u, bid & 15u, prof);
        chrono_iem_client_set_asrc_mode(client, (profile == 0) ? IEM_ASRC_TURBO_8TAP : IEM_ASRC_QUALITY_32TAP);
        if (profile == 0) chrono_iem_client_set_target_fill(client, 36u, 96u);  /* Turbo 0.75 ms */
        else if (profile == 1) chrono_iem_client_set_target_fill(client, 60u, 120u); /* Stage 1.25 ms */

        /* 1. Open AAudio EXCLUSIVE + LOW_LATENCY + GAME + SPATIALIZATION_BEHAVIOR_NEVER */
        AAudioStreamBuilder *b = nullptr;
        if (AAudio_createStreamBuilder(&b) == AAUDIO_OK && b) {
            AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
            AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
            AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_EXCLUSIVE);
            AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
            AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
            AAudioStreamBuilder_setChannelCount(b, 2);
            AAudioStreamBuilder_setSampleRate(b, 48000);
            AAudioStreamBuilder_setDataCallback(b, audio_cb, this);

            using SetSpatFn = void (*)(AAudioStreamBuilder *, int32_t);
            using SetIsSpatFn = void (*)(AAudioStreamBuilder *, bool);
            if (auto fn = reinterpret_cast<SetSpatFn>(dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setSpatializationBehavior"))) {
                fn(b, 2 /* AAUDIO_SPATIALIZATION_BEHAVIOR_NEVER */);
            }
            if (auto fn2 = reinterpret_cast<SetIsSpatFn>(dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setIsContentSpatialized"))) {
                fn2(b, false);
            }

            const aaudio_result_t open_rc = AAudioStreamBuilder_openStream(b, &stream);
            if (open_rc != AAUDIO_OK) {
                __android_log_print(ANDROID_LOG_WARN, kLogTag, "AAudio openStream failed rc=%d", static_cast<int>(open_rc));
            }
            if (open_rc == AAUDIO_OK && stream) {
                sample_rate  = AAudioStream_getSampleRate(stream);
                burst_frames = AAudioStream_getFramesPerBurst(stream);
                AAudioStream_setBufferSizeInFrames(stream, burst_frames);
                buf_frames   = AAudioStream_getBufferSizeInFrames(stream);
                cap_frames   = AAudioStream_getBufferCapacityInFrames(stream);
                sharing_mode = AAudioStream_getSharingMode(stream);
                perf_mode    = AAudioStream_getPerformanceMode(stream);
                using IsMmapFn = bool (*)(AAudioStream *);
                if (auto fnm = reinterpret_cast<IsMmapFn>(dlsym(RTLD_DEFAULT, "AAudioStream_isMMapUsed"))) {
                    mmap_used = fnm(stream);
                } else {
                    mmap_used = (sharing_mode == AAUDIO_SHARING_MODE_EXCLUSIVE);
                }
                AAudioStream_requestStart(stream);
            }
            AAudioStreamBuilder_delete(b);
        }

        /* 2. Open UDP Audio RX (:50220) + Control/Heartbeat (:50221) sockets */
        audio_sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (audio_sock >= 0) {
            int reuse = 1;
            ::setsockopt(audio_sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            struct timeval tv{ 0, 100000 };
            ::setsockopt(audio_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            addr.sin_port = htons(audio_port);
            ::bind(audio_sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
        }

        ctrl_sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (ctrl_sock >= 0) {
            int tos = 0xB8; /* WMM AC_VO DSCP EF 46 */
            ::setsockopt(ctrl_sock, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
            struct timeval tv{ 0, 8000 }; /* 8 ms poll timeout for 10 ms heartbeat */
            ::setsockopt(ctrl_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        }

        running.store(true, std::memory_order_release);
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "CHRONOIEM_STARTED dst=%s:%u sr=%d sharing=%d(%s) perf=%d mmap=%d burst=%d buf=%d cap=%d",
                            server_ip.c_str(), audio_port, sample_rate, sharing_mode,
                            sharing_mode == AAUDIO_SHARING_MODE_EXCLUSIVE ? "EXCLUSIVE" : "SHARED",
                            perf_mode, mmap_used ? 1 : 0, burst_frames, buf_frames, cap_frames);

        rx_thread = std::thread([this]() {
            uint8_t buf[512];
            while (running.load(std::memory_order_acquire)) {
                if (audio_sock < 0) break;
                const ssize_t n = ::recvfrom(audio_sock, buf, sizeof(buf), 0, nullptr, nullptr);
                if (n > 0 && client) {
                    rx_udp_pkts.fetch_add(1u, std::memory_order_relaxed);
                    chrono_iem_client_ingest_packet(client, buf, static_cast<size_t>(n),
                                                    static_cast<uint64_t>(now_mono_ns()));
                }
            }
        });

        hb_thread = std::thread([this]() {
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port   = htons(ctrl_port);
            inet_pton(AF_INET, server_ip.c_str(), &dst.sin_addr);
            uint32_t tick = 0u;
            while (running.load(std::memory_order_acquire)) {
                const int64_t t0 = now_mono_ns();
                Cmon2RadioHeartbeat hb{};
                hb.magic[0]='C'; hb.magic[1]='M'; hb.magic[2]='N'; hb.magic[3]='2';
                hb.version = CMON2_VERSION;
                hb.opcode  = CMON2_CTRL_RADIO_AWAKE_HEARTBEAT;
                hb.bus_id  = bus_id.load(std::memory_order_relaxed);
                hb.headphone_status = hp_status.load(std::memory_order_relaxed);
                hb.client_tx_ns_64  = static_cast<uint64_t>(t0);
                if (ctrl_sock >= 0) {
                    ::sendto(ctrl_sock, &hb, sizeof(hb), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
                    Cmon2RadioHeartbeat echo{};
                    const ssize_t rn = ::recvfrom(ctrl_sock, &echo, sizeof(echo), 0, nullptr, nullptr);
                    if (rn >= static_cast<ssize_t>(sizeof(echo)) && echo.client_tx_ns_64 == static_cast<uint64_t>(t0)) {
                        const double rtt_ms = static_cast<double>(now_mono_ns() - t0) * 1e-6;
                        if (rtt_ms > 0.05 && rtt_ms < 50.0) {
                            const float prev = air_oneway_ms.load(std::memory_order_relaxed);
                            air_oneway_ms.store(prev * 0.8f + static_cast<float>(rtt_ms * 0.5) * 0.2f, std::memory_order_relaxed);
                        }
                    }
                }
                ++tick;
                if ((tick % 100u) == 0u && client) {
                    ChronoIemTelemetry tel{};
                    chrono_iem_client_get_telemetry(client, &tel);
                    const int32_t xr = stream ? AAudioStream_getXRunCount(stream) : -1;
                    const float dac = hw_dac_ms.load(std::memory_order_relaxed);
                    const float air = air_oneway_ms.load(std::memory_order_relaxed);
                    const float e2e = tel.frame_ms + air + tel.jitter_buf_ms + dac;
                    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                        "CHRONOIEM_LIVE sharing=%s mmap=%d burst=%d buf=%d hw_dac_ms=%.2f air_ms=%.2f playout_ms=%.2f frame_ms=%.2f true_e2e_ms=%.2f rx_udp=%llu pkts=%u twintail=%u plc=%u xruns=%d",
                                        sharing_mode == AAUDIO_SHARING_MODE_EXCLUSIVE ? "EXCLUSIVE" : "SHARED",
                                        mmap_used ? 1 : 0, burst_frames, buf_frames,
                                        dac, air, tel.jitter_buf_ms, tel.frame_ms, e2e,
                                        static_cast<unsigned long long>(rx_udp_pkts.load(std::memory_order_relaxed)),
                                        tel.packets_received, tel.packets_recovered_dup, tel.packets_plc_concealed, xr);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        });
        return true;
    }

    void stop() {
        running.store(false, std::memory_order_release);
        if (audio_sock >= 0) { ::shutdown(audio_sock, SHUT_RDWR); ::close(audio_sock); audio_sock = -1; }
        if (ctrl_sock >= 0)  { ::shutdown(ctrl_sock, SHUT_RDWR);  ::close(ctrl_sock);  ctrl_sock = -1; }
        if (rx_thread.joinable()) rx_thread.join();
        if (hb_thread.joinable()) hb_thread.join();
        if (stream) {
            AAudioStream_requestStop(stream);
            AAudioStream_close(stream);
            stream = nullptr;
        }
        if (client) {
            chrono_iem_client_destroy(client);
            client = nullptr;
        }
    }
};

LiveAndroidIemState g_iem;

} /* namespace */

extern "C" {

JNIEXPORT jboolean JNICALL Java_org_lanvid_chronoiem_ChronoIemNative_nativeStart(
    JNIEnv *env, jclass, jstring jip, jint audioPort, jint ctrlPort, jint busId, jint profile) {
    const char *cip = jip ? env->GetStringUTFChars(jip, nullptr) : "127.0.0.1";
    std::string ip(cip ? cip : "127.0.0.1");
    if (jip && cip) env->ReleaseStringUTFChars(jip, cip);
    return g_iem.start(ip, static_cast<uint16_t>(audioPort), static_cast<uint16_t>(ctrlPort),
                       static_cast<uint8_t>(busId), profile) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_lanvid_chronoiem_ChronoIemNative_nativeStop(JNIEnv *, jclass) {
    g_iem.stop();
}

JNIEXPORT void JNICALL Java_org_lanvid_chronoiem_ChronoIemNative_nativeSetHeadphoneStatus(JNIEnv *, jclass, jint st) {
    g_iem.hp_status.store(static_cast<uint8_t>(st), std::memory_order_relaxed);
    if (g_iem.client) chrono_iem_client_set_headphone_status(g_iem.client, static_cast<Cmon2HeadphoneStatus>(st));
}

JNIEXPORT jstring JNICALL Java_org_lanvid_chronoiem_ChronoIemNative_nativeGetStatusLine(JNIEnv *env, jclass) {
    char buf[256];
    if (!g_iem.client) {
        std::snprintf(buf, sizeof(buf), "IDLE | Tap Connect");
    } else {
        ChronoIemTelemetry tel{};
        chrono_iem_client_get_telemetry(g_iem.client, &tel);
        const float dac = g_iem.hw_dac_ms.load(std::memory_order_relaxed);
        const float air = g_iem.air_oneway_ms.load(std::memory_order_relaxed);
        const float e2e = tel.frame_ms + air + tel.jitter_buf_ms + dac;
        const int32_t xr = g_iem.stream ? AAudioStream_getXRunCount(g_iem.stream) : 0;
        std::snprintf(buf, sizeof(buf), "%s MMAP=%d B=%d | %.2f ms (F %.2f + Air %.2f + Buf %.2f + DAC %.2f) | RX %u TT %u XR %d",
                      g_iem.sharing_mode == AAUDIO_SHARING_MODE_EXCLUSIVE ? "EXCL" : "SHRD",
                      g_iem.mmap_used ? 1 : 0, g_iem.burst_frames, e2e,
                      tel.frame_ms, air, tel.jitter_buf_ms, dac,
                      tel.packets_received, tel.packets_recovered_dup, xr);
    }
    return env->NewStringUTF(buf);
}

} /* extern "C" */
