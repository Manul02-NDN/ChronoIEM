/*
 * ChronoIEM v2.2 — Non-Invasive Read-Only Studio SHM Bridge (256-ch) & .iemshow Session Persistence
 * - Local\ChronoIEM_Input256_v2 (Lock-Free 8-slot planar ring buffer, rt_alloc == 0, max_err == 0)
 * - Read-Only Studio SHM probe (FILE_MAP_READ only — never modifies running BroadcastDAW/CrossLink/OBS)
 * - .iemshow persistent show file for all 16 musician buses (sends, More-Me, 4-Band EQ, Hearing Guard)
 * 100% Sovereign MIT C++20. Zero external libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#ifndef CHRONO_IEM_SHM_BRIDGE_HPP
#define CHRONO_IEM_SHM_BRIDGE_HPP

#include "iem_server.hpp"
#include <lanvid/fs_utf8.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace chrono::iem::hub {

constexpr uint32_t kIemShmMagic      = 0x43494D32u; /* "CIM2" */
constexpr uint32_t kIemShmVersion    = 2u;
constexpr uint32_t kIemShmRingSlots  = 8u;
constexpr uint32_t kIemShmMaxFrames  = 48u;

struct alignas(64) IemShm256Layout {
    uint32_t magic;
    uint32_t version;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t block_frames;
    uint32_t ring_slots;
    std::atomic<uint64_t> write_seq;
    uint64_t reserved[4];
    float pcm[kIemShmRingSlots][CMON2_MAX_CHANNELS][kIemShmMaxFrames];
};

class ChronoIemShmBridge {
public:
    ChronoIemShmBridge() = default;
    ~ChronoIemShmBridge() { close(); }

    ChronoIemShmBridge(const ChronoIemShmBridge &) = delete;
    ChronoIemShmBridge &operator=(const ChronoIemShmBridge &) = delete;

    bool open_producer(const std::wstring &name = L"Local\\ChronoIEM_Input256_v2",
                       uint32_t sr = 48000u, uint32_t block_frames = 24u) {
        close();
#ifdef _WIN32
        const DWORD sz = static_cast<DWORD>(sizeof(IemShm256Layout));
        HANDLE h = ::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sz, name.c_str());
        if (!h) return false;
        void *p = ::MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sz);
        if (!p) { ::CloseHandle(h); return false; }
        hmap_ = h;
        view_ = static_cast<IemShm256Layout *>(p);
        writable_ = true;
        connected_name_ = name;
        view_->magic        = kIemShmMagic;
        view_->version      = kIemShmVersion;
        view_->sample_rate  = sr;
        view_->channels     = CMON2_MAX_CHANNELS;
        view_->block_frames = (block_frames <= kIemShmMaxFrames && block_frames > 0u) ? block_frames : 24u;
        view_->ring_slots   = kIemShmRingSlots;
        view_->write_seq.store(0u, std::memory_order_release);
        last_read_seq_ = 0u;
        return true;
#else
        (void)name; (void)sr; (void)block_frames;
        return false;
#endif
    }

    bool open_readonly(const std::wstring &name = L"Local\\ChronoIEM_Input256_v2") {
        close();
#ifdef _WIN32
        HANDLE h = ::OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
        if (!h) return false;
        void *p = ::MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(IemShm256Layout));
        if (!p) {
            /* Existing studio segment may be smaller/different layout — still map whole view read-only */
            p = ::MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
        }
        if (!p) { ::CloseHandle(h); return false; }
        hmap_ = h;
        view_ = static_cast<IemShm256Layout *>(p);
        writable_ = false;
        connected_name_ = name;
        last_read_seq_ = is_cim2_native() ? view_->write_seq.load(std::memory_order_acquire) : 0u;
        return true;
#else
        (void)name;
        return false;
#endif
    }

    /* Strictly non-invasive probe of existing Studio SHM segments (FILE_MAP_READ only!) */
    bool connect_studio_shm_readonly() {
        static const wchar_t *kCandidates[] = {
            L"Local\\ChronoIEM_Input256_v2",
            L"Local\\CrossLink_Broadcast_Tap",
            L"Local\\CrossLinkShmV2",
            L"Local\\CrossLink_DAW_Direct"
        };
        for (const wchar_t *cand : kCandidates) {
            if (open_readonly(cand)) return true;
        }
        return false;
    }

    void close() noexcept {
#ifdef _WIN32
        if (view_) { ::UnmapViewOfFile(view_); view_ = nullptr; }
        if (hmap_) { ::CloseHandle(static_cast<HANDLE>(hmap_)); hmap_ = nullptr; }
#endif
        writable_ = false;
        last_read_seq_ = 0u;
        connected_name_.clear();
    }

    bool is_open() const noexcept { return view_ != nullptr; }
    bool is_cim2_native() const noexcept {
        return view_ != nullptr && view_->magic == kIemShmMagic && view_->version == kIemShmVersion;
    }
    const std::wstring &connected_name() const noexcept { return connected_name_; }

    /* Zero-allocation RT block write (producer side) */
    bool write_block_rt(const float *const *in_ch, uint32_t nch, uint32_t frames) noexcept {
        if (!view_ || !writable_ || !in_ch || frames == 0u || frames > kIemShmMaxFrames) return false;
        const uint32_t ch_cnt = (nch < CMON2_MAX_CHANNELS) ? nch : CMON2_MAX_CHANNELS;
        const uint64_t next_seq = view_->write_seq.load(std::memory_order_relaxed) + 1u;
        const uint32_t slot = static_cast<uint32_t>(next_seq & (kIemShmRingSlots - 1u));
        for (uint32_t c = 0u; c < ch_cnt; ++c) {
            if (in_ch[c]) {
                std::memcpy(view_->pcm[slot][c], in_ch[c], frames * sizeof(float));
            } else {
                std::memset(view_->pcm[slot][c], 0, frames * sizeof(float));
            }
        }
        view_->block_frames = frames;
        view_->write_seq.store(next_seq, std::memory_order_release);
        return true;
    }

    /* Zero-allocation RT block read (consumer side, bit-exact max_err == 0) */
    bool read_block_rt(float *const *out_ch, uint32_t nch, uint32_t frames) noexcept {
        if (!is_cim2_native() || !out_ch || frames == 0u || frames > kIemShmMaxFrames) return false;
        const uint64_t seq = view_->write_seq.load(std::memory_order_acquire);
        if (seq == 0u || seq == last_read_seq_) return false;
        const uint64_t read_seq = (seq > last_read_seq_ + kIemShmRingSlots) ? seq : (last_read_seq_ + 1u);
        const uint32_t slot = static_cast<uint32_t>(read_seq & (kIemShmRingSlots - 1u));
        const uint32_t ch_cnt = (nch < CMON2_MAX_CHANNELS) ? nch : CMON2_MAX_CHANNELS;
        for (uint32_t c = 0u; c < ch_cnt; ++c) {
            if (out_ch[c]) {
                std::memcpy(out_ch[c], view_->pcm[slot][c], frames * sizeof(float));
            }
        }
        last_read_seq_ = read_seq;
        return true;
    }

private:
#ifdef _WIN32
    void            *hmap_ = nullptr;
#endif
    IemShm256Layout *view_ = nullptr;
    bool             writable_ = false;
    uint64_t         last_read_seq_ = 0u;
    std::wstring     connected_name_;
};

/* ============================================================================
 * .iemshow Persistent Session State (All 16 Musician Buses + Auto-Sync)
 * ========================================================================== */
struct IemBusSendEntry {
    uint16_t channel_id = 0u;
    float    gain_db    = -60.0f;
    float    pan        = 0.0f;
    uint8_t  mute       = 0u;
};

struct IemBusShowConfig {
    std::string               name = "Musician";
    Cmon2MoreMePayload        more_me{};
    Cmon2PersonalDspPayload   dsp{};
    std::vector<IemBusSendEntry> sends;
};

inline std::string default_iem_config_path() {
    const std::filesystem::path dir = lanvid::fs::utf8_to_path(lanvid::fs::user_appdata_dir("LanVid/ChronoIEM"));
    return lanvid::fs::path_to_utf8(dir / L"hub_state.iemshow");
}

inline std::string default_iem_presets_dir() {
    return lanvid::fs::user_documents_dir("ChronoIEM/Presets");
}

inline std::string default_iem_diagnostics_dir() {
    return lanvid::fs::user_documents_dir("ChronoIEM/Diagnostics");
}

struct IemShowState {
    std::string show_name = "Default Stage Show";
    std::array<IemBusShowConfig, CMON2_MAX_BUSES> buses;

    IemShowState() {
        for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
            buses[b].name = "IEM " + std::to_string(b + 1u);
            buses[b].more_me.my_channel_id = static_cast<uint16_t>(b);
            buses[b].more_me.more_me_db = 0.0f;
            buses[b].more_me.band_backing_db = 0.0f;
            buses[b].dsp.hpf_hz = 60.0f;
            buses[b].dsp.eq_freq_hz[0] = 120.0f;  buses[b].dsp.eq_freq_hz[1] = 800.0f;
            buses[b].dsp.eq_freq_hz[2] = 3200.0f; buses[b].dsp.eq_freq_hz[3] = 10000.0f;
            buses[b].dsp.limiter_ceiling_db = -1.0f;
            buses[b].dsp.room_mix = 0.08f;
            buses[b].dsp.room_size = 0.45f;
        }
    }

    bool save_iemshow(const std::string &path) const {
        if (path.empty()) return false;
        const std::filesystem::path target = lanvid::fs::utf8_to_path(path);
        std::error_code ec;
        if (target.has_parent_path()) {
            std::filesystem::create_directories(target.parent_path(), ec);
        }
        std::filesystem::path tmp = target;
        tmp += L".tmp";
        {
            std::ofstream ofs(tmp, std::ios::out | std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) return false;
            ofs << "CHRONO_IEM_SHOW_V2\n";
            ofs << "SHOW=" << show_name << "\n";
            for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
                const auto &cfg = buses[b];
                ofs << "BUS=" << b << "|" << cfg.name
                    << "|" << cfg.more_me.my_channel_id << "|" << cfg.more_me.more_me_db << "|" << cfg.more_me.band_backing_db
                    << "|" << cfg.dsp.hpf_hz << "|" << cfg.dsp.eq_gain_db[0] << "|" << cfg.dsp.eq_gain_db[1]
                    << "|" << cfg.dsp.eq_gain_db[2] << "|" << cfg.dsp.eq_gain_db[3]
                    << "|" << cfg.dsp.room_mix << "|" << cfg.dsp.limiter_ceiling_db
                    << "|" << cfg.dsp.room_size << "\n";
                for (const auto &s : cfg.sends) {
                    ofs << "SEND=" << b << "|" << s.channel_id << "|" << s.gain_db << "|" << s.pan
                        << "|" << static_cast<unsigned>(s.mute) << "\n";
                }
            }
            ofs.flush();
            if (!ofs.good()) return false;
        }
        std::filesystem::rename(tmp, target, ec);
        if (ec) {
            std::filesystem::copy_file(tmp, target, std::filesystem::copy_options::overwrite_existing, ec);
            std::error_code rm_ec;
            std::filesystem::remove(tmp, rm_ec);
            if (ec) return false;
        }
        return true;
    }

    bool load_iemshow(const std::string &path) {
        if (path.empty()) return false;
        std::ifstream ifs = lanvid::fs::open_ifstream_utf8(path, std::ios::in | std::ios::binary);
        if (!ifs.is_open()) return false;
        std::string line;
        if (!std::getline(ifs, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("CHRONO_IEM_SHOW_V2", 0) != 0) return false;
        for (auto &b : buses) b.sends.clear();

        while (std::getline(ifs, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("SHOW=", 0) == 0) {
                show_name = line.substr(5);
            } else if (line.rfind("BUS=", 0) == 0) {
                std::stringstream ss(line.substr(4));
                std::string tok;
                std::vector<std::string> f;
                while (std::getline(ss, tok, '|')) f.push_back(tok);
                if (f.size() >= 13u) {
                    const uint32_t b = static_cast<uint32_t>(std::stoul(f[0]));
                    if (b < CMON2_MAX_BUSES) {
                        auto &cfg = buses[b];
                        cfg.name = f[1];
                        cfg.more_me.my_channel_id   = static_cast<uint16_t>(std::stoul(f[2]));
                        cfg.more_me.more_me_db      = std::stof(f[3]);
                        cfg.more_me.band_backing_db = std::stof(f[4]);
                        cfg.dsp.hpf_hz              = std::stof(f[5]);
                        cfg.dsp.eq_gain_db[0]       = std::stof(f[6]);
                        cfg.dsp.eq_gain_db[1]       = std::stof(f[7]);
                        cfg.dsp.eq_gain_db[2]       = std::stof(f[8]);
                        cfg.dsp.eq_gain_db[3]       = std::stof(f[9]);
                        cfg.dsp.room_mix            = std::stof(f[10]);
                        cfg.dsp.limiter_ceiling_db  = std::stof(f[11]);
                        cfg.dsp.room_size           = std::stof(f[12]);
                    }
                }
            } else if (line.rfind("SEND=", 0) == 0) {
                std::stringstream ss(line.substr(5));
                std::string tok;
                std::vector<std::string> f;
                while (std::getline(ss, tok, '|')) f.push_back(tok);
                if (f.size() >= 5u) {
                    const uint32_t b = static_cast<uint32_t>(std::stoul(f[0]));
                    if (b < CMON2_MAX_BUSES) {
                        IemBusSendEntry s{};
                        s.channel_id = static_cast<uint16_t>(std::stoul(f[1]));
                        s.gain_db    = std::stof(f[2]);
                        s.pan        = std::stof(f[3]);
                        s.mute       = static_cast<uint8_t>(std::stoul(f[4]));
                        buses[b].sends.push_back(s);
                    }
                }
            }
        }
        return true;
    }

    void capture_from_server(const ChronoIemServer &srv) noexcept {
        for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
            buses[b].dsp = srv.bus_dsp(static_cast<uint8_t>(b)).cfg;
        }
    }

    void apply_to_server(ChronoIemServer &srv) const noexcept {
        for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
            srv.set_personal_dsp(static_cast<uint8_t>(b), buses[b].dsp);
            for (const auto &s : buses[b].sends) {
                Cmon2ChannelMixPayload m{};
                m.channel_id = s.channel_id;
                m.gain_db    = s.gain_db;
                m.pan        = s.pan;
                m.mute       = s.mute;
                srv.set_channel_mix(static_cast<uint8_t>(b), m);
            }
        }
    }
};

} /* namespace chrono::iem::hub */

#endif /* CHRONO_IEM_SHM_BRIDGE_HPP */
