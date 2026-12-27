/*
 * ChronoIEM v2.0 — Ultra-Low-Latency Client Receiver (STAGE_IEM_ULTRA_LOCK < 5 ms)
 * Features:
 *   - 1+1 Micro-Offset Duplicate (+0.5 ms) & 3+1 Causal XOR-FEC recovery
 *   - Hard anti-bloat cap (target 60 smp = 1.25 ms, max 120 smp = 2.50 ms) with 16-smp overlap-snap
 *   - PI-PLL + 256-phase x 32-tap SIMD Polyphase Kaiser-Sinc ASRC (±1000 ppm, 0 buffer slips)
 *   - Causal Micro-PLC with 16-smp equal-power resume crossfade
 *   - Strictly rt_alloc == 0 & 0 mutexes in ingest_packet() and render_audio_rt()
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#ifndef CHRONO_IEM_CLIENT_HPP
#define CHRONO_IEM_CLIENT_HPP

#include "chrono_iem/chrono_iem_c_api.h"
#include "chrono_iem/cmon2_protocol.h"
#include "iem_asrc.hpp"
#include "iem_codecs.hpp"

#include <array>
#include <atomic>
#include <cstdint>

namespace chrono::iem {

class ChronoIemClient {
public:
    static constexpr uint32_t kRingCap     = 4096u;
    static constexpr uint32_t kRingMask    = kRingCap - 1u;
    static constexpr uint32_t kSeqWin      = 64u;
    static constexpr uint32_t kXfadeSmp    = 16u;

    ChronoIemClient(uint32_t sample_rate = 48000u,
                    uint8_t bus_id = 0u,
                    Cmon2LatencyProfile profile = CMON2_PROFILE_STAGE_IEM_ULTRA_LOCK);

    void set_profile(Cmon2LatencyProfile profile) noexcept;
    void set_asrc_mode(Cmon2AsrcMode mode) noexcept { asrc_mode_.store(mode, std::memory_order_release); }
    Cmon2AsrcMode asrc_mode() const noexcept { return asrc_mode_.load(std::memory_order_acquire); }
    void set_output_sample_rate(uint32_t out_sr) noexcept {
        if (out_sr >= 8000u && out_sr <= 192000u) out_sr_.store(out_sr, std::memory_order_release);
    }
    uint32_t output_sample_rate() const noexcept { return out_sr_.load(std::memory_order_acquire); }
    void set_target_fill_samples(uint32_t target_smp, uint32_t max_cap_smp) noexcept {
        target_fill_ = target_smp;
        max_cap_fill_ = max_cap_smp;
    }
    void set_dac_hw_ms(float dac_ms) noexcept { dac_hw_ms_.store(dac_ms, std::memory_order_relaxed); }
    void set_headphone_status(Cmon2HeadphoneStatus st) noexcept { hp_status_.store(static_cast<uint8_t>(st), std::memory_order_relaxed); }
    void set_net_oneway_ms_estimate(float ms) noexcept { net_oneway_ms_.store(ms, std::memory_order_relaxed); }

    /* Talent PTT Talkback Return (Phone -> Engineer PFL, ZDF 100 Hz HPF + Gate + Limiter + ADPCM, rt_alloc == 0) */
    void set_ptt_talkback(bool active) noexcept { ptt_talkback_on_.store(active, std::memory_order_release); }
    bool ptt_talkback_active() const noexcept { return ptt_talkback_on_.load(std::memory_order_acquire); }
    int  push_talkback_mic_rt(const float *mono_in, uint32_t frames, const uint8_t key16[16],
                              uint8_t *out_pkt, size_t out_cap) noexcept;

    /* Seamless Wi-Fi AP Roaming & Socket Re-Anchor (< 3 ms, 16-sample overlap, rt_alloc == 0) */
    void   notify_wifi_roam_rt(float new_rtt_ms) noexcept;
    size_t pack_roaming_heartbeat_rt(const uint8_t key16[16], uint16_t new_audio_port_host,
                                     uint64_t now_ns, uint8_t *out_pkt, size_t out_cap) noexcept;
    uint32_t roam_reanchor_count() const noexcept { return roam_reanchors_.load(std::memory_order_relaxed); }

    /* Lock-free packet ingestion (returns 1 if accepted/recovered, 0 if dup/ignored, -1 if invalid) */
    int ingest_packet(const uint8_t *packet_bytes, size_t packet_len, uint64_t rx_mono_ns) noexcept;

    /* Hard-RT Audio Output Callback (STRICTLY rt_alloc == 0, 0 mutexes!) */
    void render_audio_rt(float *out_l, float *out_r, uint32_t frames) noexcept;

    void get_telemetry(ChronoIemTelemetry &out) const noexcept;

private:
    struct SeqSlot {
        uint32_t seq     = UINT32_MAX;
        uint16_t pay_len = 0u;
        uint8_t  codec   = 0u;
        uint16_t frames  = 48u;
        uint8_t  payload[CMON2_MAX_AUDIO_PAYLOAD]{};
    };

    void push_decoded_frame(const float *l, const float *r, uint32_t frames) noexcept;
    void pop_one_input_sample(float &l, float &r) noexcept;

    uint32_t sr_     = 48000u;
    std::atomic<uint32_t> out_sr_{48000u};
    uint8_t  bus_id_ = 0u;
    uint32_t target_fill_  = 60u;  /* 1.25 ms @ 48 kHz in STAGE_IEM_ULTRA_LOCK */
    uint32_t max_cap_fill_ = 120u; /* 2.50 ms hard anti-bloat cap */
    uint32_t last_frame_smp_ = 48u;

    /* Lock-free SPSC stereo playout ring */
    alignas(64) std::array<float, kRingCap> ring_l_{};
    alignas(64) std::array<float, kRingCap> ring_r_{};
    std::atomic<uint32_t> r_idx_{0u};
    std::atomic<uint32_t> w_idx_{0u};

    /* 64-slot sequence window for 1+1 Micro-Dup deduplication & 3+1 XOR-FEC recovery */
    std::array<SeqSlot, kSeqWin> seq_win_{};
    bool     has_first_seq_ = false;
    uint32_t highest_seq_   = 0u;

    /* PI-PLL + 32-tap Quality / 8-tap Turbo SIMD Polyphase Kaiser-Sinc ASRC */
    PolyphaseAsrc32 asrc_;
    PolyphaseAsrc8  asrc8_;
    std::atomic<Cmon2AsrcMode> asrc_mode_{IEM_ASRC_QUALITY_32TAP};
    double   pll_integrator_ = 0.0;
    double   pll_ratio_      = 1.0;
    double   asrc_frac_      = 0.0;
    bool     primed_         = false;

    /* Micro-PLC & 16-sample equal-power crossfade state */
    bool     in_plc_         = false;
    float    plc_last_l_     = 0.0f;
    float    plc_last_r_     = 0.0f;
    float    plc_decay_      = 1.0f;
    uint32_t resume_xfade_   = 0u;
    float    resume_from_l_  = 0.0f;
    float    resume_from_r_  = 0.0f;

    /* Telemetry counters */
    std::atomic<float>    dac_hw_ms_{1.33f};
    std::atomic<float>    net_oneway_ms_{0.75f};
    std::atomic<uint8_t>  hp_status_{CMON2_HP_WIRED_LOWLAT};
    std::atomic<uint8_t>  talkback_active_{0u};
    std::atomic<uint32_t> pkts_rx_{0u};
    std::atomic<uint32_t> pkts_dup_rec_{0u};
    std::atomic<uint32_t> pkts_fec_rec_{0u};
    std::atomic<uint32_t> pkts_plc_{0u};
    std::atomic<uint32_t> buf_snaps_{0u};
    std::atomic<uint32_t> buf_slips_{0u};
    std::atomic<float>    pll_ppm_{0.0f};
    std::atomic<uint32_t> last_fill_{0u};

    /* Talent PTT Talkback Return state (ZDF 100 Hz HPF + Gate + Limiter, rt_alloc == 0) */
    std::atomic<bool>     ptt_talkback_on_{false};
    uint64_t              ctrl_tx_nonce_{1u};
    float                 tb_hpf_ic1_{0.0f};
    float                 tb_hpf_ic2_{0.0f};
    float                 tb_gate_env_{0.0f};
    float                 tb_gate_gain_{0.0f};

    /* Seamless Wi-Fi Roaming state */
    std::atomic<uint32_t> roam_reanchors_{0u};
    [[maybe_unused]] float last_out_l_{0.0f};
    [[maybe_unused]] float last_out_r_{0.0f};
};

} /* namespace chrono::iem */

#endif /* CHRONO_IEM_CLIENT_HPP */
