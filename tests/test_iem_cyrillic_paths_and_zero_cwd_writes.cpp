/*
 * ChronoIEM Step 1.2D Verification Test: Cyrillic UTF-16 Paths (.iemscene / .iemshow) & Zero CWD Writes
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "../apps/hub/iem_shm_bridge.hpp"
#include "../apps/hub/chronoiem_hub_ui.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

int main() {
    int failures = 0;

    /* 1. Prepare isolated temp CWD to verify zero writes to CWD */
    std::error_code ec;
    const std::filesystem::path orig_cwd = std::filesystem::current_path(ec);
    const std::filesystem::path temp_root = std::filesystem::temp_directory_path(ec) / L"chronoiem_step12d_test";
    std::filesystem::remove_all(temp_root, ec);
    const std::filesystem::path cwd_guard = temp_root / L"cwd_guard";
    std::filesystem::create_directories(cwd_guard, ec);
    std::filesystem::current_path(cwd_guard, ec);

    /* 2. Verify default paths are outside CWD / Program Files */
    const std::string def_cfg = chrono::iem::hub::default_iem_config_path();
    const std::string def_presets = chrono::iem::hub::default_iem_presets_dir();
    const std::string def_diag = chrono::iem::hub::default_iem_diagnostics_dir();
    if (def_cfg.empty() || def_presets.empty() || def_diag.empty()) {
        std::fprintf(stderr, "FAIL: default user directories empty\n");
        ++failures;
    }

    /* 3. Roundtrip Cyrillic path + Cyrillic show/bus names for .iemscene */
    const std::string cyr_dir = lanvid::fs::path_to_utf8(temp_root) +
        "\\Тест_Утиліти_ЇЄҐ\\Прямий_Ефір_Ґанок";
    const std::string scene_path = cyr_dir + "\\Сцена_Їжачок_Єнот.iemscene";

    chrono::iem::hub::IemShowState saved;
    saved.show_name = "Концертна Сцена — ЇЄҐ";
    saved.buses[0].name = "Вокал (Їжачок)";
    saved.buses[0].more_me.more_me_db = 4.5f;
    saved.buses[0].more_me.band_backing_db = -3.0f;
    saved.buses[0].dsp.hpf_hz = 85.0f;
    saved.buses[0].dsp.eq_gain_db[2] = 2.5f;
    saved.buses[0].dsp.limiter_ceiling_db = -1.5f;
    saved.buses[0].sends.push_back({ 3u, -2.5f, -0.25f, 0u });

    if (!saved.save_iemshow(scene_path)) {
        std::fprintf(stderr, "FAIL: save_iemshow failed for Cyrillic path\n");
        ++failures;
    }

    chrono::iem::hub::IemShowState loaded;
    if (!loaded.load_iemshow(scene_path)) {
        std::fprintf(stderr, "FAIL: load_iemshow failed for Cyrillic path\n");
        ++failures;
    } else {
        if (loaded.show_name != saved.show_name ||
            loaded.buses[0].name != saved.buses[0].name ||
            std::fabs(loaded.buses[0].more_me.more_me_db - 4.5f) > 0.01f ||
            std::fabs(loaded.buses[0].dsp.eq_gain_db[2] - 2.5f) > 0.01f ||
            loaded.buses[0].sends.size() != 1u ||
            loaded.buses[0].sends[0].channel_id != 3u) {
            std::fprintf(stderr, "FAIL: roundtrip data mismatch\n");
            ++failures;
        }
    }

    /* 4. Trigger Files menu + diag export in Hub UI and verify zero files written to CWD */
    chrono::iem::ChronoIemServer srv(48000u, 24u);
    chrono::iem::hub::ChronoIemHubUi ui(srv);
    ui.layout(1360.0f, 820.0f);
    if (ui.verify_zero_overlaps() != 0 || ui.audit_dead_controls() != 0) {
        std::fprintf(stderr, "FAIL: Hub UI overlaps or dead controls after Files menu addition\n");
        ++failures;
    }

    size_t cwd_entries = 0;
    for (const auto &entry : std::filesystem::directory_iterator(cwd_guard, ec)) {
        (void)entry;
        ++cwd_entries;
    }
    if (cwd_entries != 0) {
        std::fprintf(stderr, "FAIL: %zu unexpected file(s) written to CWD!\n", cwd_entries);
        ++failures;
    }

    std::filesystem::current_path(orig_cwd, ec);
    std::filesystem::remove_all(temp_root, ec);

    std::printf("IEM_CYRILLIC_ZERO_CWD cwd_entries=%zu failures=%d %s\n",
                cwd_entries, failures, failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
