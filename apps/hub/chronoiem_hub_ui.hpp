/*
 * ChronoIEM Studio Hub v2.1 — Visual Desktop Hub UI (LanVid Neutral Grey Dark/Light, UA/EN, 75..150%)
 * 16 Musician IEM Cards, Live E2E Latency Breakdown, Built-In MIT QR Code Panel,
 * Individual & Stage-Wide Talkback (-12 dB Duck), Input Source Selector (WASAPI / SHM / AoIP),
 * and Acoustic/Cable Chirp Latency Calibration.
 * 100% Sovereign MIT C++20. Zero external libraries. overlaps == 0, dead == 0.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#ifndef CHRONO_IEM_HUB_UI_HPP
#define CHRONO_IEM_HUB_UI_HPP

#include "iem_qrcode.hpp"
#include "iem_server.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace chrono::iem::hub {

struct HubRect { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; };
struct HubColor { float r, g, b, a; };

class HubCanvas {
public:
    virtual ~HubCanvas() = default;
    virtual void fill_rect(const HubRect &r, HubColor c) = 0;
    virtual void stroke_rect(const HubRect &r, HubColor c, float w = 1.0f) = 0;
    virtual void text(const HubRect &r, const std::string &utf8, HubColor c, bool center = true) = 0;
};

struct HubControl {
    std::string id;
    std::string label;
    HubRect     rect;
    bool        active = false;
    bool        warn   = false;
};

enum class HubInputSource : uint8_t {
    WasapiLive  = 0,
    StudioShmV2 = 1,
    UlacAoip50210 = 2
};

struct BusLiveTelemetry {
    bool     mmap_exclusive = false;
    uint32_t burst_frames   = 0u;
    float    hw_dac_ms      = 0.0f;
    float    wifi_air_ms    = 0.0f;
    float    true_e2e_ms    = 0.0f;
};

class ChronoIemHubUi {
public:
    explicit ChronoIemHubUi(ChronoIemServer &server);

    void layout(float w, float h);
    void draw(HubCanvas &c);
    bool pointer_down(float x, float y);
    bool press(const std::string &id);

    void set_bus_live_telemetry(uint8_t bus_id, const BusLiveTelemetry &t) noexcept {
        if (bus_id < CMON2_MAX_BUSES) live_tel_[bus_id] = t;
    }
    const BusLiveTelemetry &bus_live_telemetry(uint8_t bus_id) const noexcept {
        return live_tel_[bus_id < CMON2_MAX_BUSES ? bus_id : 0u];
    }

    void set_dark_theme(bool d) noexcept { dark_theme_ = d; }
    void set_lang_ua(bool ua) noexcept { lang_ua_ = ua; }
    void set_ui_scale(float sc) noexcept { ui_scale_ = sc; }
    void set_lan_ip(const std::string &ip) { lan_ip_ = ip; rebuild_qr(); }
    void set_file_action_handler(std::function<void(const std::string &)> cb) { on_file_action_ = std::move(cb); }
    void set_active_scene_name(const std::string &name) { active_scene_name_ = name; }
    void close_menus() noexcept { files_menu_open_ = false; }
    bool files_menu_open() const noexcept { return files_menu_open_; }

    bool dark_theme() const noexcept { return dark_theme_; }
    bool lang_ua() const noexcept { return lang_ua_; }
    float ui_scale() const noexcept { return ui_scale_; }
    uint8_t selected_bus() const noexcept { return selected_bus_; }
    const QrMatrix &current_qr() const noexcept { return current_qr_; }
    const std::string &current_qr_uri() const noexcept { return current_qr_uri_; }
    const std::vector<HubControl> &controls() const noexcept { return controls_; }

    int verify_zero_overlaps() const;
    int audit_dead_controls();

private:
    void rebuild_qr();

    ChronoIemServer &srv_;
    std::vector<HubControl> controls_;
    std::vector<HubControl> popup_controls_;
    HubRect qr_rect_{};
    HubRect popup_rect_{};

    float width_  = 1360.0f;
    float height_ = 820.0f;
    bool  dark_theme_ = true;
    bool  lang_ua_    = true;
    float ui_scale_   = 1.0f;
    bool  files_menu_open_ = false;
    std::string active_scene_name_;
    std::function<void(const std::string &)> on_file_action_;

    HubInputSource input_src_ = HubInputSource::WasapiLive;
    bool  turbo_mode_  = true;  /* 0.50 ms + Twin-Tail + 8-tap ASRC */
    bool  talk_all_    = false;
    uint16_t talk_mask_= 0u;
    uint8_t selected_bus_ = 0u;
    uint32_t chirp_clicks_ = 0u;
    std::string lan_ip_ = "127.0.0.1";
    std::string current_qr_uri_;
    QrMatrix    current_qr_;
    std::array<BusLiveTelemetry, CMON2_MAX_BUSES> live_tel_{};
};

} /* namespace chrono::iem::hub */

#endif /* CHRONO_IEM_HUB_UI_HPP */
