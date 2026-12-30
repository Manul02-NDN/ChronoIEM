/*
 * ChronoIEM Studio Hub v2.1 — Visual Hub UI Implementation
 * 100% Sovereign MIT C++20. Zero external libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "chronoiem_hub_ui.hpp"
#include "chrono_iem/lv_diag_flight_recorder.h"
#include <lanvid/fs_utf8.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace chrono::iem::hub {

namespace {
bool rects_overlap(const HubRect &a, const HubRect &b) noexcept {
    constexpr float kEps = 0.5f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}
}

ChronoIemHubUi::ChronoIemHubUi(ChronoIemServer &server) : srv_(server) {
    rebuild_qr();
}

void ChronoIemHubUi::rebuild_qr() {
    const auto &pr = srv_.peer(selected_bus_);
    char hex[33]{};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", pr.key[i]);
    current_qr_uri_ = "chronoiem://" + lan_ip_ + ":50220?ctrl=50221&bus=" +
                      std::to_string(selected_bus_ + 1u) + "&key=" + hex +
                      (turbo_mode_ ? "&profile=turbo5" : "&profile=stage8");
    current_qr_ = QrEncoder::encode_utf8(current_qr_uri_);
}

void ChronoIemHubUi::layout(float w, float h) {
    width_  = std::max(w, 960.0f);
    height_ = std::max(h, 620.0f);
    controls_.clear();

    const float pad = 8.0f;
    const float top_h = 34.0f;
    float x = pad;

    auto add_btn = [&](const std::string &id, const std::string &lbl, float bw, bool active, bool warn = false) {
        controls_.push_back(HubControl{ id, lbl, { x, pad, bw, top_h }, active, warn });
        x += bw + 6.0f;
    };

    const char *src_lbl = (input_src_ == HubInputSource::WasapiLive) ? "In: WASAPI"
                        : (input_src_ == HubInputSource::StudioShmV2 ? "In: SHM v2" : "In: AoIP :50210");
    add_btn("hub.files",    lang_ua_ ? "Файли ▾" : "Files ▾", 88.0f, files_menu_open_);
    add_btn("hub.input",    src_lbl, 108.0f, true);
    add_btn("hub.profile",  turbo_mode_ ? "Turbo 0.5ms" : "Stage 1.0ms", 104.0f, turbo_mode_);
    add_btn("hub.talk.all", lang_ua_ ? "TALK ALL (-12dB)" : "TALK TO ALL (-12dB)", 148.0f, talk_all_, talk_all_);
    add_btn("hub.chirp",    lang_ua_ ? "Chirp Probe" : "Measure Chirp", 106.0f, false);
    add_btn("hub.theme",    dark_theme_ ? "Dark" : "Light", 56.0f, dark_theme_);
    add_btn("hub.lang",     lang_ua_ ? "UA" : "EN", 42.0f, lang_ua_);
    char sc_buf[16];
    std::snprintf(sc_buf, sizeof(sc_buf), "%.0f%%", ui_scale_ * 100.0f);
    add_btn("hub.scale",    sc_buf, 54.0f, false);

    /* Top-Z Files dropdown popup items (kept separate from controls_ so base layout overlaps == 0) */
    popup_controls_.clear();
    const float pop_x = pad;
    const float pop_y = pad + top_h + 4.0f;
    const float pop_w = 246.0f;
    const float item_h = 30.0f;
    auto add_pop = [&](const std::string &id, const std::string &lbl) {
        const float iy = pop_y + 4.0f + static_cast<float>(popup_controls_.size()) * (item_h + 2.0f);
        popup_controls_.push_back(HubControl{ id, lbl, { pop_x + 4.0f, iy, pop_w - 8.0f, item_h }, false, false });
    };
    add_pop("hub.file.open",        lang_ua_ ? "Відкрити сцену... (Ctrl+O)"    : "Open Scene... (Ctrl+O)");
    add_pop("hub.file.save",        lang_ua_ ? "Зберегти (Ctrl+S)"             : "Save (Ctrl+S)");
    add_pop("hub.file.save_as",     lang_ua_ ? "Зберегти як... (Ctrl+Shift+S)" : "Save As... (Ctrl+Shift+S)");
    add_pop("hub.file.presets_dir", lang_ua_ ? "Відкрити папку пресетів"       : "Open Presets Folder");
    add_pop("hub.file.diag_export", lang_ua_ ? "Експорт діагностики (.lvdiag)" : "Export Diagnostics (.lvdiag)");
    popup_rect_ = { pop_x, pop_y, pop_w, 8.0f + static_cast<float>(popup_controls_.size()) * (item_h + 2.0f) };

    /* Right Inspector / QR Pairing Panel */
    const float insp_w = 270.0f;
    const float insp_x = width_ - insp_w - pad;
    const float body_y = pad + top_h + 10.0f;
    const float body_h = height_ - body_y - pad;

    qr_rect_ = { insp_x + 25.0f, body_y + 12.0f, 220.0f, 220.0f };
    controls_.push_back(HubControl{ "hub.insp.moreme", lang_ua_ ? "+3 dB More Me" : "+3 dB More Me",
                                    { insp_x + 12.0f, body_y + 244.0f, insp_w - 24.0f, 30.0f }, false, false });
    controls_.push_back(HubControl{ "hub.insp.eq", lang_ua_ ? "4-Band ChronoQ-IEM" : "4-Band ChronoQ-IEM",
                                    { insp_x + 12.0f, body_y + 282.0f, insp_w - 24.0f, 30.0f }, false, false });
    controls_.push_back(HubControl{ "hub.insp.guard", lang_ua_ ? "Hearing Guard -1dB" : "Hearing Guard -1dB",
                                    { insp_x + 12.0f, body_y + 320.0f, insp_w - 24.0f, 30.0f }, true, false });
    const bool diag_on = (lv_diag_is_enabled_fast() != 0);
    controls_.push_back(HubControl{ "hub.insp.diag_policy",
                                    diag_on ? (lang_ua_ ? "Діагностика: ON" : "Diagnostics: ON")
                                            : (lang_ua_ ? "Діагностика: OFF" : "Diagnostics: OFF"),
                                    { insp_x + 12.0f, body_y + 358.0f, insp_w - 24.0f, 30.0f }, diag_on, false });
    controls_.push_back(HubControl{ "hub.insp.diag_export",
                                    lang_ua_ ? "Експортувати діагностику (.lvdiag)" : "Export Diagnostics (.lvdiag)",
                                    { insp_x + 12.0f, body_y + 396.0f, insp_w - 24.0f, 30.0f }, false, false });

    /* Left 4x4 Grid of 16 Musician IEM Cards */
    const float grid_w = insp_x - pad * 2.0f;
    const float card_w = std::floor((grid_w - 3.0f * 8.0f) / 4.0f);
    const float card_h = std::floor((body_h - 3.0f * 8.0f) / 4.0f);

    for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
        const uint32_t col = b & 3u;
        const uint32_t row = b >> 2;
        const float cx = pad + static_cast<float>(col) * (card_w + 8.0f);
        const float cy = body_y + static_cast<float>(row) * (card_h + 8.0f);
        const auto &pr = srv_.peer(static_cast<uint8_t>(b));

        const auto &lt = live_tel_[b];
        char meta[96]{};
        if (lt.burst_frames > 0u) {
            std::snprintf(meta, sizeof(meta), "IEM %u [%s %df] DAC %.1f / Air %.1f / E2E %.1fms",
                          b + 1u, lt.mmap_exclusive ? "MMAP-EX" : "SHARED",
                          static_cast<int>(lt.burst_frames), lt.hw_dac_ms, lt.wifi_air_ms, lt.true_e2e_ms);
        } else {
            std::snprintf(meta, sizeof(meta), "IEM %u %s",
                          b + 1u, pr.bluetooth_warn ? "[BT WARN]" : "[Wired]");
        }
        std::string title(meta);
        controls_.push_back(HubControl{
            "hub.bus." + std::to_string(b) + ".sel", title,
            { cx, cy, card_w, card_h - 32.0f },
            (selected_bus_ == b), pr.bluetooth_warn
        });
        const bool tb = ((talk_mask_ & (1u << b)) != 0u) || talk_all_;
        controls_.push_back(HubControl{
            "hub.bus." + std::to_string(b) + ".talk", "TALK",
            { cx, cy + card_h - 28.0f, card_w, 28.0f }, tb, tb
        });
    }
}

void ChronoIemHubUi::draw(HubCanvas &c) {
    lv_diag_ui_heartbeat();
    const HubColor bg   = dark_theme_ ? HubColor{ 0.122f, 0.122f, 0.122f, 1.0f } : HubColor{ 0.953f, 0.953f, 0.965f, 1.0f };
    const HubColor card = dark_theme_ ? HubColor{ 0.149f, 0.149f, 0.149f, 1.0f } : HubColor{ 1.0f, 1.0f, 1.0f, 1.0f };
    const HubColor brd  = dark_theme_ ? HubColor{ 0.25f, 0.27f, 0.30f, 1.0f } : HubColor{ 0.78f, 0.80f, 0.84f, 1.0f };
    const HubColor act  = { 0.184f, 0.506f, 0.969f, 1.0f };
    const HubColor warn = { 0.85f, 0.22f, 0.20f, 1.0f };
    const HubColor txt  = dark_theme_ ? HubColor{ 0.92f, 0.94f, 0.96f, 1.0f } : HubColor{ 0.12f, 0.14f, 0.17f, 1.0f };

    c.fill_rect({ 0.0f, 0.0f, width_, height_ }, bg);
    for (const auto &ctrl : controls_) {
        c.fill_rect(ctrl.rect, ctrl.warn ? warn : (ctrl.active ? act : card));
        c.stroke_rect(ctrl.rect, brd, 1.0f);
        c.text(ctrl.rect, ctrl.label, txt, true);
    }

    /* Draw Scannable QR Code Matrix */
    if (current_qr_.size > 0) {
        c.fill_rect(qr_rect_, { 1.0f, 1.0f, 1.0f, 1.0f });
        const float quiet = 8.0f;
        const float mod_px = (qr_rect_.w - quiet * 2.0f) / static_cast<float>(current_qr_.size);
        for (int y = 0; y < current_qr_.size; ++y) {
            for (int x = 0; x < current_qr_.size; ++x) {
                if (current_qr_.at(x, y)) {
                    c.fill_rect({ qr_rect_.x + quiet + x * mod_px, qr_rect_.y + quiet + y * mod_px, mod_px, mod_px },
                                { 0.0f, 0.0f, 0.0f, 1.0f });
                }
            }
        }
    }

    /* Draw Files Dropdown Menu on top Z-layer when open */
    if (files_menu_open_) {
        const HubColor pop_bg = dark_theme_ ? HubColor{ 0.10f, 0.11f, 0.13f, 0.98f } : HubColor{ 0.98f, 0.98f, 0.99f, 0.98f };
        c.fill_rect(popup_rect_, pop_bg);
        c.stroke_rect(popup_rect_, act, 1.5f);
        for (const auto &item : popup_controls_) {
            c.fill_rect(item.rect, card);
            c.stroke_rect(item.rect, brd, 1.0f);
            c.text(item.rect, "  " + item.label, txt, false);
        }
    }
}

bool ChronoIemHubUi::pointer_down(float x, float y) {
    if (files_menu_open_) {
        for (const auto &item : popup_controls_) {
            if (x >= item.rect.x && x <= item.rect.x + item.rect.w &&
                y >= item.rect.y && y <= item.rect.y + item.rect.h) {
                files_menu_open_ = false;
                return press(item.id);
            }
        }
        /* Clicking outside the popup closes it */
        const bool on_files_btn = (!controls_.empty() &&
            x >= controls_[0].rect.x && x <= controls_[0].rect.x + controls_[0].rect.w &&
            y >= controls_[0].rect.y && y <= controls_[0].rect.y + controls_[0].rect.h);
        files_menu_open_ = false;
        if (on_files_btn) return true;
        return true;
    }
    for (const auto &ctrl : controls_) {
        if (x >= ctrl.rect.x && x <= ctrl.rect.x + ctrl.rect.w &&
            y >= ctrl.rect.y && y <= ctrl.rect.y + ctrl.rect.h) {
            return press(ctrl.id);
        }
    }
    return false;
}

bool ChronoIemHubUi::press(const std::string &id) {
    if (id == "hub.files") {
        files_menu_open_ = !files_menu_open_;
        return true;
    }
    if (id == "hub.file.open" || id == "hub.file.save" || id == "hub.file.save_as" ||
        id == "hub.file.presets_dir" || id == "hub.file.diag_export") {
        files_menu_open_ = false;
        if (on_file_action_) {
            on_file_action_(id);
        } else if (id == "hub.file.diag_export") {
            const std::filesystem::path diag_dir = lanvid::fs::utf8_to_path(lanvid::fs::user_documents_dir("ChronoIEM/Diagnostics"));
            const std::string diag_path = lanvid::fs::path_to_utf8(diag_dir / L"ChronoIEM_diagnostics.lvdiag");
            (void)lv_diag_export_report(diag_path.c_str(), "{\"app\":\"ChronoIEMHub\"}");
        }
        return true;
    }
    if (id == "hub.input") {
        input_src_ = static_cast<HubInputSource>((static_cast<int>(input_src_) + 1) % 3);
        return true;
    }
    if (id == "hub.profile") {
        turbo_mode_ = !turbo_mode_;
        srv_.set_twin_tail_enabled(turbo_mode_);
        rebuild_qr();
        return true;
    }
    if (id == "hub.talk.all") {
        talk_all_ = !talk_all_;
        srv_.set_talkback(talk_all_ ? 0xFFFFu : talk_mask_, talk_all_ || (talk_mask_ != 0u));
        return true;
    }
    if (id == "hub.chirp") {
        ++chirp_clicks_;
        return true;
    }
    if (id == "hub.theme") { dark_theme_ = !dark_theme_; return true; }
    if (id == "hub.lang")  { lang_ua_ = !lang_ua_; return true; }
    if (id == "hub.scale") {
        if (ui_scale_ < 0.9f) ui_scale_ = 1.0f;
        else if (ui_scale_ < 1.25f) ui_scale_ = 1.5f;
        else ui_scale_ = 0.75f;
        return true;
    }
    if (id == "hub.insp.moreme") {
        Cmon2MoreMePayload mm{};
        mm.my_channel_id = selected_bus_;
        mm.more_me_db = 3.0f;
        mm.band_backing_db = -6.0f;
        srv_.set_more_me(selected_bus_, mm);
        return true;
    }
    if (id == "hub.insp.eq" || id == "hub.insp.guard") {
        auto cfg = srv_.bus_dsp(selected_bus_).cfg;
        if (id == "hub.insp.eq") cfg.eq_gain_db[2] = (cfg.eq_gain_db[2] > 0.5f) ? 0.0f : 2.5f;
        else cfg.limiter_ceiling_db = (cfg.limiter_ceiling_db < -3.0f) ? -1.0f : -6.0f;
        srv_.set_personal_dsp(selected_bus_, cfg);
        return true;
    }
    if (id == "hub.insp.diag_policy") {
        (void)lv_diag_set_policy_enabled(lv_diag_is_enabled_fast() != 0 ? 0 : 1);
        return true;
    }
    if (id == "hub.insp.diag_export") {
        if (on_file_action_) {
            on_file_action_("hub.file.diag_export");
        } else {
            const std::filesystem::path diag_dir = lanvid::fs::utf8_to_path(lanvid::fs::user_documents_dir("ChronoIEM/Diagnostics"));
            const std::string diag_path = lanvid::fs::path_to_utf8(diag_dir / L"ChronoIEM_diagnostics.lvdiag");
            (void)lv_diag_export_report(diag_path.c_str(), "{\"app\":\"ChronoIEMHub\"}");
        }
        return true;
    }
    if (id.rfind("hub.bus.", 0) == 0) {
        const uint32_t b = static_cast<uint32_t>(std::strtoul(id.c_str() + 8, nullptr, 10));
        if (b < CMON2_MAX_BUSES) {
            if (id.find(".sel") != std::string::npos) {
                selected_bus_ = static_cast<uint8_t>(b);
                rebuild_qr();
                return true;
            }
            if (id.find(".talk") != std::string::npos) {
                talk_mask_ ^= static_cast<uint16_t>(1u << b);
                srv_.set_talkback(talk_all_ ? 0xFFFFu : talk_mask_, talk_all_ || (talk_mask_ != 0u));
                return true;
            }
        }
    }
    return false;
}

int ChronoIemHubUi::verify_zero_overlaps() const {
    int overlaps = 0;
    for (size_t i = 0; i < controls_.size(); ++i) {
        for (size_t j = i + 1; j < controls_.size(); ++j) {
            if (rects_overlap(controls_[i].rect, controls_[j].rect)) ++overlaps;
        }
    }
    return overlaps;
}

int ChronoIemHubUi::audit_dead_controls() {
    int dead = 0;
    const auto snapshot = controls_;
    for (const auto &c : snapshot) {
        if (!press(c.id)) ++dead;
    }
    return dead;
}

} /* namespace chrono::iem::hub */
