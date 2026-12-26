/*
 * ChronoIEM v2.0 — Ultra-Low-Latency Client Implementation + C99 Mobile ABI
 * 100% Sovereign MIT C++20. Zero third-party libraries. Strictly rt_alloc == 0 in RT paths.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_client.hpp"
#include "iem_crypto.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace chrono::iem {

ChronoIemClient::ChronoIemClient(uint32_t sample_rate, uint8_t bus_id, Cmon2LatencyProfile profile)
    : sr_(sample_rate >= 8000u ? sample_rate : 48000u), bus_id_(bus_id & 15u) {
    set_profile(profile);
    for (auto &s : seq_win_) s.seq = UINT32_MAX;
}

void ChronoIemClient::set_profile(Cmon2LatencyProfile profile) noexcept {
    if (profile == CMON2_PROFILE_DIRECTOR_SMOOTH_LOCK) {
        target_fill_  = (sr_ * 15u) / 1000u; /* 15.0 ms (720 smp @ 48 kHz) */
        max_cap_fill_ = target_fill_ * 2u;
    } else {
        target_fill_  = (sr_ * 125u) / 100000u; /* 1.25 ms (60 smp @ 48 kHz) */
        max_cap_fill_ = (sr_ * 250u) / 100000u; /* 2.50 ms (120 smp @ 48 kHz) hard anti-bloat cap */
    }
}

void ChronoIemClient::push_decoded_frame(const float *l, const float *r, uint32_t frames) noexcept {
    uint32_t w = w_idx_.load(std::memory_order_relaxed);
    const uint32_t r_cur = r_idx_.load(std::memory_order_acquire);
    const uint32_t fill = (w - r_cur) & kRingMask;

    if (fill + frames >= kRingCap - 16u) {
        buf_slips_.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    for (uint32_t i = 0u; i < frames; ++i) {
        ring_l_[w] = l[i];
        ring_r_[w] = r[i];
        w = (w + 1u) & kRingMask;
    }
    w_idx_.store(w, std::memory_order_release);
}

int ChronoIemClient::ingest_packet(const uint8_t *packet_bytes, size_t packet_len, uint64_t /*rx_mono_ns*/) noexcept {
    if (!packet_bytes || packet_len < sizeof(Cmon2AudioHeader) + 8u) return -1;
    Cmon2AudioHeader hdr{};
    std::memcpy(&hdr, packet_bytes, sizeof(hdr));
    if (hdr.magic[0] != CMON2_MAGIC_0 || hdr.magic[1] != CMON2_MAGIC_1 ||
        hdr.magic[2] != CMON2_MAGIC_2 || hdr.magic[3] != CMON2_MAGIC_3 ||
        hdr.version != CMON2_VERSION || hdr.bus_id != bus_id_) {
        return -1;
    }
    if (hdr.frame_samples == 0u || hdr.frame_samples > CMON2_MAX_FRAME_SAMPLES ||
        hdr.payload_bytes > CMON2_MAX_AUDIO_PAYLOAD ||
        packet_len < sizeof(Cmon2AudioHeader) + 8u + hdr.payload_bytes) {
        return -1;
    }

    const uint8_t *payload = packet_bytes + sizeof(Cmon2AudioHeader) + 8u;
    talkback_active_.store((hdr.flags & CMON2_FLAG_TALKBACK_DUCK) ? 1u : 0u, std::memory_order_relaxed);
    last_frame_smp_ = hdr.frame_samples;

    /* 3+1 Causal XOR-FEC parity packet: recover missing single packet in [seq-2, seq-1, seq] */
    if ((hdr.flags & CMON2_FLAG_XOR_FEC_PARITY) != 0u) {
        if (hdr.seq_32 < 2u) return 0;
        const uint32_t s[3] = { hdr.seq_32 - 2u, hdr.seq_32 - 1u, hdr.seq_32 };
        int missing = -1;
        int present_cnt = 0;
        for (int k = 0; k < 3; ++k) {
            if (seq_win_[s[k] & (kSeqWin - 1u)].seq == s[k]) ++present_cnt;
            else missing = k;
        }
        if (present_cnt == 2 && missing >= 0) {
            uint8_t rec_pay[CMON2_MAX_AUDIO_PAYLOAD]{};
            std::memcpy(rec_pay, payload, hdr.payload_bytes);
            for (int k = 0; k < 3; ++k) {
                if (k == missing) continue;
                const auto &sl = seq_win_[s[k] & (kSeqWin - 1u)];
                for (uint16_t i = 0u; i < hdr.payload_bytes; ++i) rec_pay[i] ^= sl.payload[i];
            }
            const uint32_t mseq = s[missing];
            auto &dst = seq_win_[mseq & (kSeqWin - 1u)];
            dst.seq = mseq; dst.pay_len = hdr.payload_bytes;
            dst.codec = hdr.codec_id; dst.frames = hdr.frame_samples;
            std::memcpy(dst.payload, rec_pay, hdr.payload_bytes);

            float dl[CMON2_MAX_FRAME_SAMPLES], dr[CMON2_MAX_FRAME_SAMPLES];
            if (decode_cmon2_audio(static_cast<Cmon2CodecId>(hdr.codec_id), rec_pay, hdr.payload_bytes, hdr.frame_samples, dl, dr)) {
                push_decoded_frame(dl, dr, hdr.frame_samples);
                pkts_fec_rec_.fetch_add(1u, std::memory_order_relaxed);
                return 1;
            }
        }
        return 0;
    }

    /* Deduplicate 1+1 Micro-Offset Duplicate (+0.5 ms) */
    auto &slot = seq_win_[hdr.seq_32 & (kSeqWin - 1u)];
    if (slot.seq == hdr.seq_32) {
        return 0; /* already received original */
    }
    if ((hdr.flags & CMON2_FLAG_MICRO_DUP_05MS) != 0u) {
        pkts_dup_rec_.fetch_add(1u, std::memory_order_relaxed);
    }

    slot.seq     = hdr.seq_32;
    slot.pay_len = hdr.payload_bytes;
    slot.codec   = hdr.codec_id;
    slot.frames  = hdr.frame_samples;
    std::memcpy(slot.payload, payload, hdr.payload_bytes);

    /* Direct-in-Callback In-Packet Twin-Tail (D=1, D=2) recovery:
     * If packet T-2 or T-1 was lost, immediately decode its embedded ADPCM tail in chronological order! */
    uint16_t primary_bytes = hdr.payload_bytes;
    if ((hdr.flags & CMON2_FLAG_TWIN_TAIL_EMBEDDED) != 0u && has_first_seq_) {
        const uint16_t tlen = static_cast<uint16_t>(8u + hdr.frame_samples);
        if (hdr.payload_bytes > 2u + tlen * 2u) {
            const uint16_t p_end = static_cast<uint16_t>(hdr.payload_bytes - 2u - tlen * 2u);
            if (payload[p_end] == static_cast<uint8_t>(tlen) && payload[p_end + 1u] == 2u) {
                primary_bytes = p_end;
                /* Recover T-2 first if missing */
                if (hdr.seq_32 >= 2u && seq_win_[(hdr.seq_32 - 2u) & (kSeqWin - 1u)].seq != (hdr.seq_32 - 2u)) {
                    float tl[CMON2_MAX_FRAME_SAMPLES], tr[CMON2_MAX_FRAME_SAMPLES];
                    if (decode_cmon2_audio(CMON2_CODEC_ULAC_IEM_ADPCM, payload + p_end + 2u + tlen, tlen, hdr.frame_samples, tl, tr)) {
                        push_decoded_frame(tl, tr, hdr.frame_samples);
                        seq_win_[(hdr.seq_32 - 2u) & (kSeqWin - 1u)].seq = hdr.seq_32 - 2u;
                        pkts_dup_rec_.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
                /* Recover T-1 second if missing */
                if (hdr.seq_32 >= 1u && seq_win_[(hdr.seq_32 - 1u) & (kSeqWin - 1u)].seq != (hdr.seq_32 - 1u)) {
                    float tl[CMON2_MAX_FRAME_SAMPLES], tr[CMON2_MAX_FRAME_SAMPLES];
                    if (decode_cmon2_audio(CMON2_CODEC_ULAC_IEM_ADPCM, payload + p_end + 2u, tlen, hdr.frame_samples, tl, tr)) {
                        push_decoded_frame(tl, tr, hdr.frame_samples);
                        seq_win_[(hdr.seq_32 - 1u) & (kSeqWin - 1u)].seq = hdr.seq_32 - 1u;
                        pkts_dup_rec_.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            }
        }
    }

    if (!has_first_seq_ || hdr.seq_32 > highest_seq_) {
        has_first_seq_ = true;
        highest_seq_ = hdr.seq_32;
    }

    float dl[CMON2_MAX_FRAME_SAMPLES], dr[CMON2_MAX_FRAME_SAMPLES];
    if (!decode_cmon2_audio(static_cast<Cmon2CodecId>(hdr.codec_id), payload, primary_bytes, hdr.frame_samples, dl, dr)) {
        return -1;
    }
    push_decoded_frame(dl, dr, hdr.frame_samples);
    pkts_rx_.fetch_add(1u, std::memory_order_relaxed);
    return 1;
}

void ChronoIemClient::pop_one_input_sample(float &l, float &r) noexcept {
    uint32_t r_cur = r_idx_.load(std::memory_order_relaxed);
    const uint32_t w_cur = w_idx_.load(std::memory_order_acquire);
    if (r_cur != w_cur) {
        l = ring_l_[r_cur];
        r = ring_r_[r_cur];
        r_idx_.store((r_cur + 1u) & kRingMask, std::memory_order_release);
    } else {
        l = 0.0f;
        r = 0.0f;
    }
}

void ChronoIemClient::render_audio_rt(float *out_l, float *out_r, uint32_t frames) noexcept {
    if (!out_l || !out_r || frames == 0u) return;

    uint32_t r_cur = r_idx_.load(std::memory_order_relaxed);
    const uint32_t w_cur = w_idx_.load(std::memory_order_acquire);
    uint32_t fill = (w_cur - r_cur) & kRingMask;

    /* Wait until primed to target_fill_ before starting playback */
    if (!primed_) {
        if (fill < target_fill_) {
            std::memset(out_l, 0, frames * sizeof(float));
            std::memset(out_r, 0, frames * sizeof(float));
            last_fill_.store(fill, std::memory_order_relaxed);
            return;
        }
        /* Prime ASRC history (8-tap Turbo for 1:1 rate, 32-tap Quality for 48->96kHz upsampling) */
        const uint32_t out_sr_p = out_sr_.load(std::memory_order_relaxed);
        const uint32_t prime_taps = (asrc_mode_.load(std::memory_order_relaxed) == IEM_ASRC_TURBO_8TAP && out_sr_p == sr_)
                                    ? PolyphaseAsrc8::kTaps : PolyphaseAsrc32::kTaps;
        for (uint32_t k = 0u; k < prime_taps && fill > 0u; ++k) {
            float sl = 0.0f, sr = 0.0f;
            pop_one_input_sample(sl, sr);
            asrc_.push_sample_rt(sl, sr);
            asrc8_.push_sample_rt(sl, sr);
            --fill;
        }
        primed_ = true;
    }

    /* STAGE_IEM_ULTRA_LOCK Anti-Bloat Cap: NEVER let buffer grow past max_cap_fill_ (2.50 ms)! */
    if (fill > max_cap_fill_) {
        const uint32_t drop = fill - target_fill_;
        /* Save outgoing boundary for 16-sample equal-power overlap-snap */
        resume_from_l_ = plc_last_l_;
        resume_from_r_ = plc_last_r_;
        resume_xfade_  = kXfadeSmp;
        r_cur = (r_cur + drop) & kRingMask;
        r_idx_.store(r_cur, std::memory_order_release);
        fill = target_fill_;
        buf_snaps_.fetch_add(1u, std::memory_order_relaxed);
    }

    const uint32_t out_sr = out_sr_.load(std::memory_order_relaxed);
    const double base_ratio = static_cast<double>(sr_) / static_cast<double>(out_sr > 0u ? out_sr : sr_);
    const uint32_t needed_in = static_cast<uint32_t>(std::ceil(static_cast<double>(frames) * base_ratio)) + 4u;

    /* Handle multi-millisecond radio stall via Causal Micro-PLC */
    if (fill < needed_in) {
        if (!in_plc_) {
            in_plc_ = true;
            plc_decay_ = 1.0f;
            pkts_plc_.fetch_add(1u, std::memory_order_relaxed);
        }
        for (uint32_t i = 0u; i < frames; ++i) {
            plc_decay_ *= 0.992f;
            const float yl = plc_last_l_ * plc_decay_;
            const float yr = plc_last_r_ * plc_decay_;
            out_l[i] = yl;
            out_r[i] = yr;
            plc_last_l_ = yl;
            plc_last_r_ = yr;
        }
        last_fill_.store(fill, std::memory_order_relaxed);
        return;
    }

    /* Leaving Micro-PLC -> initiate smooth 16-sample equal-power crossfade */
    if (in_plc_) {
        in_plc_ = false;
        resume_from_l_ = plc_last_l_;
        resume_from_r_ = plc_last_r_;
        resume_xfade_  = kXfadeSmp;
    }

    /* PI-PLL tracking crystal drift (±1000 ppm) around target_fill_ */
    const double err = static_cast<double>(fill) - static_cast<double>(target_fill_);
    pll_integrator_ = std::clamp(pll_integrator_ + err * 2.5e-7, -0.0010, 0.0010);
    pll_ratio_      = std::clamp(1.0 + err * 2.0e-5 + pll_integrator_, 0.9990, 1.0010);
    pll_ppm_.store(static_cast<float>((pll_ratio_ - 1.0) * 1.0e6), std::memory_order_relaxed);

    const bool use_turbo8 = (asrc_mode_.load(std::memory_order_relaxed) == IEM_ASRC_TURBO_8TAP) && (out_sr == sr_);
    const double step_ratio = base_ratio * pll_ratio_;
    for (uint32_t i = 0u; i < frames; ++i) {
        asrc_frac_ += step_ratio;
        while (asrc_frac_ >= 1.0) {
            float sl = 0.0f, sr = 0.0f;
            pop_one_input_sample(sl, sr);
            if (use_turbo8) asrc8_.push_sample_rt(sl, sr);
            else            asrc_.push_sample_rt(sl, sr);
            asrc_frac_ -= 1.0;
        }
        float yl = 0.0f, yr = 0.0f;
        if (use_turbo8) asrc8_.eval_rt(asrc_frac_, yl, yr);
        else            asrc_.eval_rt(asrc_frac_, yl, yr);

        if (resume_xfade_ > 0u) {
            const float t = static_cast<float>(kXfadeSmp - resume_xfade_ + 1u) / static_cast<float>(kXfadeSmp);
            yl = resume_from_l_ * (1.0f - t) + yl * t;
            yr = resume_from_r_ * (1.0f - t) + yr * t;
            --resume_xfade_;
        }

        out_l[i] = yl;
        out_r[i] = yr;
        plc_last_l_ = yl;
        plc_last_r_ = yr;
    }

    const uint32_t r_end = r_idx_.load(std::memory_order_relaxed);
    const uint32_t w_end = w_idx_.load(std::memory_order_acquire);
    last_fill_.store((w_end - r_end) & kRingMask, std::memory_order_relaxed);
}

void ChronoIemClient::notify_wifi_roam_rt(float new_rtt_ms) noexcept {
    if (new_rtt_ms > 0.0f && new_rtt_ms < 200.0f) {
        net_oneway_ms_.store(0.5f * new_rtt_ms, std::memory_order_relaxed);
    }
    /* Reset stale Min-RTT / PLL integrator; arm 16-sample overlap re-anchor only if playout ring snapped/starved */
    pll_integrator_ = 0.0;
    pll_ratio_      = 1.0;
    const uint32_t fill = (w_idx_.load(std::memory_order_acquire) - r_idx_.load(std::memory_order_relaxed)) & kRingMask;
    if (in_plc_ || fill == 0u || fill > max_cap_fill_) {
        resume_from_l_ = plc_last_l_;
        resume_from_r_ = plc_last_r_;
        resume_xfade_  = kXfadeSmp;
    }
    roam_reanchors_.fetch_add(1u, std::memory_order_relaxed);
}

size_t ChronoIemClient::pack_roaming_heartbeat_rt(const uint8_t key16[16], uint16_t new_audio_port_host,
                                                  uint64_t now_ns, uint8_t *out_pkt, size_t out_cap) noexcept {
    const size_t total = sizeof(Cmon2CtrlHeader) + sizeof(Cmon2RoamingHeartbeatPayload);
    if (!key16 || !out_pkt || out_cap < total) return 0u;
    Cmon2CtrlHeader hdr{};
    hdr.magic[0] = CMON2_MAGIC_0; hdr.magic[1] = CMON2_MAGIC_1;
    hdr.magic[2] = CMON2_MAGIC_2; hdr.magic[3] = CMON2_MAGIC_3;
    hdr.version  = CMON2_VERSION;
    hdr.opcode   = CMON2_CTRL_ROAMING_REANCHOR_HB;
    hdr.bus_id   = bus_id_;
    hdr.nonce_64 = ctrl_tx_nonce_++;
    Cmon2RoamingHeartbeatPayload rm{};
    rm.new_audio_port_host = new_audio_port_host;
    rm.client_tx_ns_64     = now_ns;
    std::memcpy(out_pkt, &hdr, sizeof(hdr));
    std::memcpy(out_pkt + sizeof(hdr), &rm, sizeof(rm));
    hdr.hmac_64 = hmac_sha256_64(key16, 16u, out_pkt, 16u, out_pkt + sizeof(hdr), sizeof(rm));
    std::memcpy(out_pkt, &hdr, sizeof(hdr));
    return total;
}

int ChronoIemClient::push_talkback_mic_rt(const float *mono_in, uint32_t frames, const uint8_t key16[16],
                                          uint8_t *out_pkt, size_t out_cap) noexcept {
    if (!ptt_talkback_on_.load(std::memory_order_acquire)) return 0;
    const size_t total = sizeof(Cmon2CtrlHeader) + sizeof(Cmon2TalentTalkbackPayload);
    if (!mono_in || !key16 || !out_pkt || frames == 0u || frames > CMON2_TALKBACK_MAX_FRAMES || out_cap < total) {
        return -1;
    }
    /* Built-in 0-lookahead ZDF 100 Hz HPF + Noise Gate + Soft Limiter (rt_alloc == 0) */
    const float g = std::tan(3.14159265358979323846f * 100.0f / static_cast<float>(sr_));
    const float k = 1.41421356f;
    const float a1 = 1.0f / (1.0f + g * (g + k));
    const float a2 = g * a1;
    const float a3 = g * a2;

    float proc[CMON2_TALKBACK_MAX_FRAMES]{};
    for (uint32_t i = 0u; i < frames; ++i) {
        const float v0 = mono_in[i];
        const float v3 = v0 - tb_hpf_ic2_;
        const float v1 = a1 * tb_hpf_ic1_ + a2 * v3;
        const float v2 = tb_hpf_ic2_ + a2 * tb_hpf_ic1_ + a3 * v3;
        tb_hpf_ic1_ = 2.0f * v1 - tb_hpf_ic1_;
        tb_hpf_ic2_ = 2.0f * v2 - tb_hpf_ic2_;
        const float hp = v0 - k * v1 - v2;

        const float av = std::fabs(hp);
        tb_gate_env_ += (av - tb_gate_env_) * (av > tb_gate_env_ ? 0.12f : 0.004f);
        const float gt_tgt = (tb_gate_env_ > 0.003f) ? 1.0f : 0.0f; /* -50 dBFS noise gate */
        tb_gate_gain_ += (gt_tgt - tb_gate_gain_) * (gt_tgt > tb_gate_gain_ ? 0.25f : 0.01f);
        const float gated = hp * tb_gate_gain_;
        /* Transparent 0-lookahead ceiling limiter: 100% linear below 0.85, soft-clip only above 0.85 */
        if (gated > 0.85f)       proc[i] = 0.85f + 0.13f * std::tanh((gated - 0.85f) / 0.13f);
        else if (gated < -0.85f) proc[i] = -0.85f - 0.13f * std::tanh((-gated - 0.85f) / 0.13f);
        else                     proc[i] = gated;
    }

    Cmon2TalentTalkbackPayload tb{};
    tb.frames      = static_cast<uint16_t>(frames);
    tb.sample_rate = sr_;
    tb.payload_bytes = encode_talkback_adpcm_mono(proc, frames, tb.adpcm, CMON2_TALKBACK_MAX_ADPCM_BYTES);
    if (tb.payload_bytes == 0u) return -1;

    Cmon2CtrlHeader hdr{};
    hdr.magic[0] = CMON2_MAGIC_0; hdr.magic[1] = CMON2_MAGIC_1;
    hdr.magic[2] = CMON2_MAGIC_2; hdr.magic[3] = CMON2_MAGIC_3;
    hdr.version  = CMON2_VERSION;
    hdr.opcode   = CMON2_PKT_TALENT_TALKBACK_UP;
    hdr.bus_id   = bus_id_;
    hdr.nonce_64 = ctrl_tx_nonce_++;

    std::memcpy(out_pkt, &hdr, sizeof(hdr));
    std::memcpy(out_pkt + sizeof(hdr), &tb, sizeof(tb));
    hdr.hmac_64 = hmac_sha256_64(key16, 16u, out_pkt, 16u, out_pkt + sizeof(hdr), sizeof(tb));
    std::memcpy(out_pkt, &hdr, sizeof(hdr));
    return static_cast<int>(total);
}

void ChronoIemClient::get_telemetry(ChronoIemTelemetry &out) const noexcept {
    const uint32_t fill = last_fill_.load(std::memory_order_relaxed);
    out.frame_ms              = (static_cast<float>(last_frame_smp_) * 1000.0f) / static_cast<float>(sr_);
    out.net_oneway_ms         = net_oneway_ms_.load(std::memory_order_relaxed);
    out.jitter_buf_ms         = (static_cast<float>(fill) * 1000.0f) / static_cast<float>(sr_);
    out.dac_hw_ms             = dac_hw_ms_.load(std::memory_order_relaxed);
    out.total_iem_ms          = out.frame_ms + out.net_oneway_ms + out.jitter_buf_ms + out.dac_hw_ms;
    out.pll_ppm_offset        = pll_ppm_.load(std::memory_order_relaxed);
    out.buf_fill_samples      = fill;
    out.packets_received      = pkts_rx_.load(std::memory_order_relaxed);
    out.packets_recovered_dup = pkts_dup_rec_.load(std::memory_order_relaxed);
    out.packets_recovered_fec = pkts_fec_rec_.load(std::memory_order_relaxed);
    out.packets_plc_concealed = pkts_plc_.load(std::memory_order_relaxed);
    out.buffer_snaps          = buf_snaps_.load(std::memory_order_relaxed);
    out.buffer_slips          = buf_slips_.load(std::memory_order_relaxed);
    out.headphone_status      = hp_status_.load(std::memory_order_relaxed);
    out.bluetooth_warning     = (out.headphone_status == CMON2_HP_BLUETOOTH_WARN) ? 1u : 0u;
    out.talkback_active       = talkback_active_.load(std::memory_order_relaxed);
    out.reserved              = 0u;
}

} /* namespace chrono::iem */

/* ============================================================================
 * Clean C99 Mobile ABI Bindings (Android AAudio EXCLUSIVE MMAP / iOS RemoteIO)
 * ========================================================================== */
struct ChronoIemClientHandle {
    chrono::iem::ChronoIemClient impl;
    ChronoIemClientHandle(uint32_t sr, uint8_t bus, Cmon2LatencyProfile prof) : impl(sr, bus, prof) {}
};

extern "C" {

ChronoIemClientHandle *chrono_iem_client_create(uint32_t sample_rate, uint8_t bus_id, Cmon2LatencyProfile profile) {
    return new ChronoIemClientHandle(sample_rate, bus_id, profile);
}

void chrono_iem_client_destroy(ChronoIemClientHandle *h) {
    delete h;
}

void chrono_iem_client_set_profile(ChronoIemClientHandle *h, Cmon2LatencyProfile profile) {
    if (h) h->impl.set_profile(profile);
}

void chrono_iem_client_set_asrc_mode(ChronoIemClientHandle *h, Cmon2AsrcMode mode) {
    if (h) h->impl.set_asrc_mode(mode);
}

void chrono_iem_client_set_output_sample_rate(ChronoIemClientHandle *h, uint32_t output_sample_rate) {
    if (h) h->impl.set_output_sample_rate(output_sample_rate);
}

void chrono_iem_client_set_target_fill(ChronoIemClientHandle *h, uint32_t target_smp, uint32_t max_cap_smp) {
    if (h) h->impl.set_target_fill_samples(target_smp, max_cap_smp);
}

void chrono_iem_client_set_dac_hw_ms(ChronoIemClientHandle *h, float dac_hw_ms) {
    if (h) h->impl.set_dac_hw_ms(dac_hw_ms);
}

void chrono_iem_client_set_net_oneway_ms(ChronoIemClientHandle *h, float net_oneway_ms) {
    if (h) h->impl.set_net_oneway_ms_estimate(net_oneway_ms);
}

void chrono_iem_client_set_headphone_status(ChronoIemClientHandle *h, Cmon2HeadphoneStatus st) {
    if (h) h->impl.set_headphone_status(st);
}

int chrono_iem_client_ingest_packet(ChronoIemClientHandle *h, const uint8_t *packet_bytes, size_t packet_len, uint64_t rx_mono_ns) {
    return h ? h->impl.ingest_packet(packet_bytes, packet_len, rx_mono_ns) : -1;
}

void chrono_iem_client_render_audio_rt(ChronoIemClientHandle *h, float *out_l, float *out_r, uint32_t frames) {
    if (h) h->impl.render_audio_rt(out_l, out_r, frames);
}

void chrono_iem_client_set_ptt_talkback(ChronoIemClientHandle *h, int active) {
    if (h) h->impl.set_ptt_talkback(active != 0);
}

int chrono_iem_client_push_talkback_mic(ChronoIemClientHandle *h,
                                        const float *mono_in,
                                        uint32_t frames,
                                        const uint8_t key16[16],
                                        uint8_t *out_pkt,
                                        size_t out_cap) {
    return h ? h->impl.push_talkback_mic_rt(mono_in, frames, key16, out_pkt, out_cap) : -1;
}

void chrono_iem_client_notify_wifi_roam(ChronoIemClientHandle *h, float new_rtt_ms) {
    if (h) h->impl.notify_wifi_roam_rt(new_rtt_ms);
}

void chrono_iem_client_get_telemetry(const ChronoIemClientHandle *h, ChronoIemTelemetry *out) {
    if (h && out) h->impl.get_telemetry(*out);
}

} /* extern "C" */
