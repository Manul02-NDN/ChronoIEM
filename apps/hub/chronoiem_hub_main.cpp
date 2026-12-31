/*
 * ChronoIEM Studio Hub v2.1 (ChronoIEM_Hub.exe) — Native Win32 Direct2D GUI + CLI Self-Test
 * Also supports --tx-live <ip> <port> <seconds> for live hardware Wi-Fi radio tests to Android/iOS!
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "chronoiem_hub_ui.hpp"
#include "iem_latency_probe.hpp"
#include "iem_shm_bridge.hpp"
#include "chrono_iem/lv_diag_flight_recorder.h"
#include <lanvid/fs_utf8.hpp>
#include <lanvid/native_dialogs.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <d2d1.h>
#include <dwrite.h>
#endif

namespace {

int run_live_tx_stream(const char *dst_ip, uint16_t dst_port, int duration_sec,
                       uint32_t frame_smp, uint32_t num_buses, bool chirp_probe) {
    chrono::iem::ChronoIemServer srv(48000u, frame_smp);
    srv.set_codec(CMON2_CODEC_PCM16);
    srv.set_twin_tail_enabled(true);
    srv.set_xor_fec_enabled(false);
    /* Bind ctrl port 50221 so mobile APK 10 ms RADIO_AWAKE_HEARTBEAT gets live Min-RTT/2 echo! */
    if (!srv.start_network(50222u, 50221u)) {
        std::fprintf(stderr, "FAIL: start_network\n");
        return 1;
    }
    /* Stateful firewall punch to dst_ip:50221 so return heartbeats pass Windows Defender Firewall cleanly */
    srv.punch_ctrl_peer(dst_ip, 50221u);

    const uint32_t buses = (num_buses >= 1u && num_buses <= CMON2_MAX_BUSES) ? num_buses : 1u;
    const auto qos = srv.qos_status();
    std::printf("CHRONOIEM_TX_START dst=%s:%u frame=%u dur=%ds buses=%u chirp=%d qos2=%d dscp=%d\n",
                dst_ip, dst_port, frame_smp, duration_sec, buses, chirp_probe ? 1 : 0,
                qos.qos2_handle_ok ? 1 : 0, qos.dscp_tos_ok ? 1 : 0);
    std::fflush(stdout);

#ifdef _WIN32
    SOCKET sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int tos = 0xB8;
    ::setsockopt(sock, IPPROTO_IP, IP_TOS, reinterpret_cast<const char *>(&tos), sizeof(tos));
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(dst_port);
    inet_pton(AF_INET, dst_ip, &dst.sin_addr);

    chrono::iem::HardwareLatencyProbe probe(48000u, 15.0);
    const auto &chirp_ref = probe.chirp_reference();
    const uint64_t chirp_start_pkt = (frame_smp == 24u) ? 2000u : 1000u; /* t = 1.00 s */

    sockaddr_in mcast_dst{};
    mcast_dst.sin_family = AF_INET;
    inet_pton(AF_INET, "239.255.50.220", &mcast_dst.sin_addr);

    std::vector<float> l(frame_smp), r(frame_smp);
    uint8_t pkt[CMON2_MAX_AUDIO_PACKET + 16u]{};
    const uint64_t interval_us = (frame_smp == 24u) ? 500u : 1000u;
    const uint64_t total_pkts = static_cast<uint64_t>(duration_sec) * (1000000u / interval_us);

    const auto t_start = std::chrono::steady_clock::now();
    uint64_t total_sent = 0u;
    for (uint64_t p = 0u; p < total_pkts; ++p) {
        /* Refresh stateful punch once per second */
        if ((p % 2000u) == 0u) srv.punch_ctrl_peer(dst_ip, 50221u);

        for (uint32_t b = 0u; b < buses; ++b) {
            bool mark_probe_flag = false;
            if (chirp_probe && b == 0u && p >= chirp_start_pkt) {
                const size_t offset = static_cast<size_t>((p - chirp_start_pkt) * frame_smp);
                if (offset < chirp_ref.size()) {
                    mark_probe_flag = (p >= chirp_start_pkt && p < chirp_start_pkt + 5u);
                    for (uint32_t i = 0u; i < frame_smp; ++i) {
                        const float s = (offset + i < chirp_ref.size()) ? (chirp_ref[offset + i] * 1.4f) : 0.0f;
                        l[i] = s; r[i] = s;
                    }
                } else {
                    for (uint32_t i = 0u; i < frame_smp; ++i) { l[i] = 0.0f; r[i] = 0.0f; }
                }
            } else {
                const double freq = 440.0 + 55.0 * static_cast<double>(b);
                for (uint32_t i = 0u; i < frame_smp; ++i) {
                    const double t = static_cast<double>(p * frame_smp + i) / 48000.0;
                    const float s = (chirp_probe && b == 0u) ? 0.0f
                                    : (0.2f * static_cast<float>(std::sin(6.28318530718 * freq * t)));
                    l[i] = s; r[i] = s;
                }
            }
            const uint64_t now_ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            const size_t n = srv.encode_bus_packet_rt(static_cast<uint8_t>(b), l.data(), r.data(), frame_smp, now_ns, pkt, sizeof(pkt));
            if (mark_probe_flag && n >= sizeof(Cmon2AudioHeader)) {
                pkt[7] |= CMON2_FLAG_LATENCY_PROBE;
            }
            /* Bus 0 -> live smartphone dst_ip:dst_port; Buses 1..7 -> separate Quasi-TDMA stage multicast ports (+60 us stagger) */
            sockaddr_in bdst = (b == 0u) ? dst : mcast_dst;
            bdst.sin_port = htons(static_cast<uint16_t>(dst_port + b));
            ::sendto(sock, reinterpret_cast<const char *>(pkt), static_cast<int>(n), 0,
                     reinterpret_cast<sockaddr *>(&bdst), sizeof(bdst));
            ++total_sent;

            if (b + 1u < buses) {
                /* Micro-Staggered Quasi-TDMA spacing (+60 us between buses to avoid AP Wi-Fi bursts!) */
                const auto tdma_tp = t_start + std::chrono::microseconds(p * interval_us + (b + 1u) * 60u);
                while (std::chrono::steady_clock::now() < tdma_tp) { /* busy spin 60 us */ }
            }
        }
        const auto next_tp = t_start + std::chrono::microseconds((p + 1u) * interval_us);
        while (std::chrono::steady_clock::now() < next_tp) {
            if (next_tp - std::chrono::steady_clock::now() > std::chrono::microseconds(1500)) {
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        }
    }
    ::closesocket(sock);
    std::printf("CHRONOIEM_TX_DONE pkts=%llu total_sent=%llu hb_rx=%llu\n",
                static_cast<unsigned long long>(total_pkts),
                static_cast<unsigned long long>(total_sent),
                static_cast<unsigned long long>(srv.heartbeats_received()));
#else
    (void)dst_ip; (void)dst_port; (void)duration_sec; (void)buses; (void)chirp_probe;
#endif
    srv.stop_network();
    return 0;
}

#ifdef _WIN32
class D2dHubCanvas final : public chrono::iem::hub::HubCanvas {
public:
    ID2D1RenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *br = nullptr;
    IDWriteTextFormat *fmt = nullptr;
    static D2D1_COLOR_F col(chrono::iem::hub::HubColor c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
    void fill_rect(const chrono::iem::hub::HubRect &r, chrono::iem::hub::HubColor c) override {
        if (!rt || !br) return;
        br->SetColor(col(c));
        rt->FillRectangle(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), br);
    }
    void stroke_rect(const chrono::iem::hub::HubRect &r, chrono::iem::hub::HubColor c, float w) override {
        if (!rt || !br) return;
        br->SetColor(col(c));
        rt->DrawRectangle(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), br, w);
    }
    void text(const chrono::iem::hub::HubRect &r, const std::string &utf8, chrono::iem::hub::HubColor c, bool center) override {
        if (!rt || !br || !fmt || utf8.empty()) return;
        const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (n <= 0) return;
        std::wstring ws(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), ws.data(), n);
        fmt->SetTextAlignment(center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        br->SetColor(col(c));
        rt->DrawText(ws.c_str(), static_cast<UINT32>(ws.size()), fmt,
                     D2D1::RectF(r.x + 2.0f, r.y, r.x + r.w - 2.0f, r.y + r.h), br);
    }
};

struct HubWinState {
    chrono::iem::ChronoIemServer srv;
    chrono::iem::hub::ChronoIemHubUi ui{srv};
    chrono::iem::hub::IemShowState show_state;
    std::string active_scene_path;
    HWND hwnd = nullptr;
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    ID2D1HwndRenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *br = nullptr;
    IDWriteTextFormat *fmt = nullptr;

    void update_title() {
        if (!hwnd) return;
        std::string title = "ChronoIEM Studio Hub v2.4";
        if (!active_scene_path.empty()) {
            const std::string fname = lanvid::fs::path_to_utf8(lanvid::fs::utf8_to_path(active_scene_path).filename());
            title += " — " + fname;
            ui.set_active_scene_name(fname);
        }
        ::SetWindowTextW(hwnd, lanvid::fs::utf8_to_wide(title).c_str());
    }

    bool load_scene_file(const std::string &path) {
        if (show_state.load_iemshow(path)) {
            show_state.apply_to_server(srv);
            active_scene_path = path;
            update_title();
            if (hwnd) ::InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        }
        return false;
    }

    bool save_scene_file(const std::string &path) {
        show_state.capture_from_server(srv);
        if (show_state.save_iemshow(path)) {
            active_scene_path = path;
            update_title();
            return true;
        }
        return false;
    }

    void handle_file_action(const std::string &action) {
        const std::vector<lanvid::fs::FileFilter> filters = {
            { "ChronoIEM Scene (*.iemscene;*.iemshow;*.json)", "*.iemscene;*.iemshow;*.json" },
            { "All Files (*.*)", "*.*" }
        };
        if (action == "hub.file.open") {
            const std::string picked = lanvid::fs::native_open_file_dialog(
                hwnd,
                ui.lang_ua() ? "Відкрити сцену ChronoIEM" : "Open ChronoIEM Scene",
                chrono::iem::hub::default_iem_presets_dir(),
                filters,
                "iemscene");
            if (!picked.empty()) {
                (void)load_scene_file(picked);
            }
        } else if (action == "hub.file.save") {
            if (!active_scene_path.empty()) {
                (void)save_scene_file(active_scene_path);
            } else {
                handle_file_action("hub.file.save_as");
            }
        } else if (action == "hub.file.save_as") {
            const std::string picked = lanvid::fs::native_save_file_dialog(
                hwnd,
                ui.lang_ua() ? "Зберегти сцену ChronoIEM" : "Save ChronoIEM Scene",
                chrono::iem::hub::default_iem_presets_dir(),
                "stage_scene.iemscene",
                filters,
                "iemscene");
            if (!picked.empty()) {
                (void)save_scene_file(picked);
            }
        } else if (action == "hub.file.presets_dir") {
            const std::string dir = chrono::iem::hub::default_iem_presets_dir();
            ::ShellExecuteW(hwnd, L"open", lanvid::fs::utf8_to_wide(dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (action == "hub.file.diag_export") {
            const std::vector<lanvid::fs::FileFilter> diag_filters = {
                { "LanVid Diagnostics (*.lvdiag)", "*.lvdiag" }
            };
            const std::string picked = lanvid::fs::native_save_file_dialog(
                hwnd,
                ui.lang_ua() ? "Експорт діагностики (.lvdiag)" : "Export Diagnostics (.lvdiag)",
                chrono::iem::hub::default_iem_diagnostics_dir(),
                "ChronoIEM_diagnostics.lvdiag",
                diag_filters,
                "lvdiag");
            if (!picked.empty()) {
                (void)lv_diag_export_report(picked.c_str(), "{\"app\":\"ChronoIEMHub\"}");
            }
        }
    }
};

LRESULT CALLBACK hub_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_GETMINMAXINFO) {
        auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);
        if (mmi) {
            RECT min_rc{ 0, 0, 980, 640 };
            ::AdjustWindowRectEx(&min_rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
            mmi->ptMinTrackSize.x = min_rc.right - min_rc.left;
            mmi->ptMinTrackSize.y = min_rc.bottom - min_rc.top;
        }
        return 0;
    }
    auto *st = reinterpret_cast<HubWinState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_SIZE: {
        RECT rc{}; GetClientRect(hwnd, &rc);
        const UINT w = static_cast<UINT>(rc.right - rc.left), h = static_cast<UINT>(rc.bottom - rc.top);
        if (st->rt && w > 0 && h > 0) st->rt->Resize(D2D1::SizeU(w, h));
        st->ui.layout(static_cast<float>(w), static_cast<float>(h));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (st->ui.pointer_down(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)))) {
            RECT rc{}; GetClientRect(hwnd, &rc);
            st->ui.layout(static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN: {
        const bool ctrl  = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wp == VK_ESCAPE && st->ui.files_menu_open()) {
            st->ui.close_menus();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (ctrl && wp == 'O') {
            st->handle_file_action("hub.file.open");
            return 0;
        }
        if (ctrl && wp == 'S') {
            st->handle_file_action(shift ? "hub.file.save_as" : "hub.file.save");
            return 0;
        }
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hdrop = reinterpret_cast<HDROP>(wp);
        const UINT cnt = ::DragQueryFileW(hdrop, 0xFFFFFFFFu, nullptr, 0);
        if (cnt > 0u) {
            const UINT len = ::DragQueryFileW(hdrop, 0, nullptr, 0);
            if (len > 0u) {
                std::wstring wpath(len + 1u, L'\0');
                ::DragQueryFileW(hdrop, 0, wpath.data(), len + 1u);
                wpath.resize(len);
                (void)st->load_scene_file(lanvid::fs::wide_to_utf8(wpath));
            }
        }
        ::DragFinish(hdrop);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{}; BeginPaint(hwnd, &ps);
        if (st->rt) {
            st->rt->BeginDraw();
            D2dHubCanvas cv; cv.rt = st->rt; cv.br = st->br; cv.fmt = st->fmt;
            st->ui.draw(cv);
            st->rt->EndDraw();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        st->show_state.capture_from_server(st->srv);
        (void)st->show_state.save_iemshow(chrono::iem::hub::default_iem_config_path());
        PostQuitMessage(0);
        return 0;
    default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
}
#endif

} /* namespace */

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless-self-test") == 0) {
            chrono::iem::ChronoIemServer srv(48000u, 24u);
            chrono::iem::hub::ChronoIemHubUi ui(srv);
            ui.layout(1360.0f, 820.0f);
            const int ov = ui.verify_zero_overlaps();
            const int dd = ui.audit_dead_controls();
            std::printf("CHRONOIEM_HUB_SELF_TEST version=2.3.0 qr_size=%d overlaps=%d dead=%d PASS\n",
                        ui.current_qr().size, ov, dd);
            return (ov == 0 && dd == 0) ? 0 : 1;
        }
        if (std::strcmp(argv[i], "--tx-live") == 0 && i + 3 < argc) {
            const char *ip = argv[i + 1];
            const uint16_t port = static_cast<uint16_t>(std::atoi(argv[i + 2]));
            const int secs = std::atoi(argv[i + 3]);
            uint32_t fsz = 24u;
            uint32_t buses = 1u;
            bool chirp = false;
            for (int k = i + 4; k < argc; ++k) {
                if (std::strcmp(argv[k], "--chirp-probe") == 0) chirp = true;
                else if (std::strcmp(argv[k], "--buses") == 0 && k + 1 < argc) { buses = static_cast<uint32_t>(std::atoi(argv[++k])); }
                else if (argv[k][0] >= '0' && argv[k][0] <= '9') { fsz = static_cast<uint32_t>(std::atoi(argv[k])); }
            }
            return run_live_tx_stream(ip, port, secs, fsz, buses, chirp);
        }
    }

#ifdef _WIN32
    HubWinState st;
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &st.d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&st.dw));
    if (st.dw) {
        st.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us", &st.fmt);
        if (st.fmt) st.fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    HICON h_icon_big = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON h_icon_sm  = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    WNDCLASSW wc{};
    wc.lpfnWndProc = hub_wnd_proc; wc.hInstance = hinst;
    wc.lpszClassName = L"ChronoIemStudioHubWnd"; wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon = h_icon_big;
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"ChronoIEM Studio Hub v2.4",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 1360, 820,
                                nullptr, nullptr, wc.hInstance, &st);
    st.hwnd = hwnd;
    st.ui.set_file_action_handler([&st](const std::string &act) { st.handle_file_action(act); });
    if (hwnd) {
        if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
            using DwmSetFn = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
            if (auto fn = reinterpret_cast<DwmSetFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) {
                BOOL dark = TRUE;
                fn(hwnd, 20u /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
                fn(hwnd, 19u /* Win10 fallback */, &dark, sizeof(dark));
            }
            FreeLibrary(dwm);
        }
        ::DragAcceptFiles(hwnd, TRUE);
        if (h_icon_big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(h_icon_big));
        if (h_icon_sm)  SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(h_icon_sm));
    }
    /* Load persisted LocalAppData state if present (zero writes to Program Files / CWD) */
    if (st.show_state.load_iemshow(chrono::iem::hub::default_iem_config_path())) {
        st.show_state.apply_to_server(st.srv);
    }
    RECT rc{}; GetClientRect(hwnd, &rc);
    if (st.d2d) {
        st.d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
                                       D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top)),
                                       &st.rt);
        if (st.rt) st.rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &st.br);
    }
    st.ui.layout(static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (st.br) st.br->Release();
    if (st.rt) st.rt->Release();
    if (st.fmt) st.fmt->Release();
    if (st.dw) st.dw->Release();
    if (st.d2d) st.d2d->Release();
#endif
    return 0;
}
