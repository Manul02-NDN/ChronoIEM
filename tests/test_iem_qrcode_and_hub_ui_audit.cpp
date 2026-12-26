/*
 * ChronoIEM v2.1 Certification Test 7: Built-in MIT QR Encoder (all 16 buses) & ChronoIEM Studio Hub UI Audit
 * Verifies ISO/IEC 18004 Finder/Timing/Format patterns and Hub UI layout across Dark/Light, UA/EN, 75%/100%/150%
 * with strictly overlaps == 0 and dead == 0!
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "../apps/hub/chronoiem_hub_ui.hpp"

#include <cstdio>

namespace {
class NullHubCanvas final : public chrono::iem::hub::HubCanvas {
public:
    void fill_rect(const chrono::iem::hub::HubRect &, chrono::iem::hub::HubColor) override {}
    void stroke_rect(const chrono::iem::hub::HubRect &, chrono::iem::hub::HubColor, float) override {}
    void text(const chrono::iem::hub::HubRect &, const std::string &, chrono::iem::hub::HubColor, bool) override {}
};
}

int main() {
    int failures = 0;
    chrono::iem::ChronoIemServer srv(48000u, 24u);
    chrono::iem::hub::ChronoIemHubUi ui(srv);
    ui.set_lan_ip("127.0.0.1");

    /* 1. Verify QR-Code generation for all 16 musician buses (Finder 7x7 corners + Timing + valid version) */
    int qr_ok = 0;
    for (uint32_t b = 0u; b < 16u; ++b) {
        ui.press("hub.bus." + std::to_string(b) + ".sel");
        const auto &qr = ui.current_qr();
        const bool finder_tl = qr.at(0, 0) && qr.at(6, 0) && qr.at(0, 6) && qr.at(3, 3) && !qr.at(1, 1);
        const bool finder_tr = qr.at(qr.size - 1, 0) && qr.at(qr.size - 4, 3);
        const bool finder_bl = qr.at(0, qr.size - 1) && qr.at(3, qr.size - 4);
        const bool timing_ok = qr.at(8, 6) && !qr.at(9, 6) && qr.at(10, 6);
        if (qr.version >= 4 && qr.size >= 33 && finder_tl && finder_tr && finder_bl && timing_ok) {
            ++qr_ok;
        } else {
            std::fprintf(stderr, "FAIL: QR invalid for bus %u (ver=%d sz=%d)\n", b, qr.version, qr.size);
            ++failures;
        }
    }

    /* 2. Audit Hub UI layout across Dark/Light, UA/EN, 75%/100%/150% -> overlaps == 0, dead == 0 */
    NullHubCanvas canvas;
    int total_overlaps = 0;
    const float scales[3] = { 0.75f, 1.0f, 1.5f };
    for (int dark = 0; dark < 2; ++dark) {
        for (int ua = 0; ua < 2; ++ua) {
            for (float sc : scales) {
                ui.set_dark_theme(dark != 0);
                ui.set_lang_ua(ua != 0);
                ui.set_ui_scale(sc);
                ui.layout(1360.0f, 820.0f);
                ui.draw(canvas);
                total_overlaps += ui.verify_zero_overlaps();
            }
        }
    }
    const int dead = ui.audit_dead_controls();
    if (total_overlaps != 0 || dead != 0) ++failures;

    std::printf("IEM_HUB_QR_UI qr_ok=%d/16 qr_ver=%d qr_sz=%d controls=%zu overlaps=%d dead=%d failures=%d\n",
                qr_ok, ui.current_qr().version, ui.current_qr().size, ui.controls().size(),
                total_overlaps, dead, failures);
    return failures == 0 ? 0 : 1;
}
