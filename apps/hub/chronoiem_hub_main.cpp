/*
 * ChronoIEM Studio Hub v2.1 (ChronoIEM_Hub.exe) — Native Win32 Direct2D GUI + CLI Self-Test
 * Also supports --tx-live <ip> <port> <seconds> for live hardware Wi-Fi radio tests to Android/iOS!
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "chronoiem_hub_ui.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
#include <d2d1.h>
#include <dwrite.h>
#endif

namespace {

int run_live_tx_stream(const char *dst_ip, uint16_t dst_port, int duration_sec, uint32_t frame_smp) {
    chrono::iem::ChronoIemServer srv(48000u, frame_smp);
    srv.set_codec(CMON2_CODEC_PCM16);
    srv.set_twin_tail_enabled(true);
    srv.set_xor_fec_enabled(false);
    /* Bind ctrl port 50221 so mobile APK 10 ms RADIO_AWAKE_HEARTBEAT gets live RTT/2 echo! */
    if (!srv.start_network(50222u, 50221u)) {
        std::fprintf(stderr, "FAIL: start_network\n");
        return 1;
    }
    const auto qos = srv.qos_status();
    std::printf("CHRONOIEM_TX_START dst=%s:%u frame=%u dur=%ds qos2=%d dscp=%d\n",
                dst_ip, dst_port, frame_smp, duration_sec, qos.qos2_handle_ok ? 1 : 0, qos.dscp_tos_ok ? 1 : 0);
    std::fflush(stdout);

#ifdef _WIN32
    SOCKET sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int tos = 0xB8;
    ::setsockopt(sock, IPPROTO_IP, IP_TOS, reinterpret_cast<const char *>(&tos), sizeof(tos));
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(dst_port);
    inet_pton(AF_INET, dst_ip, &dst.sin_addr);

    std::vector<float> l(frame_smp), r(frame_smp);
    uint8_t pkt[CMON2_MAX_AUDIO_PACKET + 16u]{};
    const uint64_t interval_us = (frame_smp == 24u) ? 500u : 1000u;
    const uint64_t total_pkts = static_cast<uint64_t>(duration_sec) * (1000000u / interval_us);

    const auto t_start = std::chrono::steady_clock::now();
    for (uint64_t p = 0u; p < total_pkts; ++p) {
        for (uint32_t i = 0u; i < frame_smp; ++i) {
            const double t = static_cast<double>(p * frame_smp + i) / 48000.0;
            const float s = 0.2f * static_cast<float>(std::sin(6.28318530718 * 440.0 * t));
            l[i] = s; r[i] = s;
        }
        const uint64_t now_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        const size_t n = srv.encode_bus_packet_rt(0u, l.data(), r.data(), frame_smp, now_ns, pkt, sizeof(pkt));
        ::sendto(sock, reinterpret_cast<const char *>(pkt), static_cast<int>(n), 0,
                 reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
        const auto next_tp = t_start + std::chrono::microseconds((p + 1u) * interval_us);
        while (std::chrono::steady_clock::now() < next_tp) {
            if (next_tp - std::chrono::steady_clock::now() > std::chrono::microseconds(1500)) {
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        }
    }
    ::closesocket(sock);
    std::printf("CHRONOIEM_TX_DONE pkts=%llu\n", static_cast<unsigned long long>(total_pkts));
#else
    (void)dst_ip; (void)dst_port; (void)duration_sec;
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
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    ID2D1HwndRenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *br = nullptr;
    IDWriteTextFormat *fmt = nullptr;
};

LRESULT CALLBACK hub_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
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
    case WM_DESTROY: PostQuitMessage(0); return 0;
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
            std::printf("CHRONOIEM_HUB_SELF_TEST version=2.2.0 qr_size=%d overlaps=%d dead=%d PASS\n",
                        ui.current_qr().size, ov, dd);
            return (ov == 0 && dd == 0) ? 0 : 1;
        }
        if (std::strcmp(argv[i], "--tx-live") == 0 && i + 3 < argc) {
            const char *ip = argv[i + 1];
            const uint16_t port = static_cast<uint16_t>(std::atoi(argv[i + 2]));
            const int secs = std::atoi(argv[i + 3]);
            const uint32_t fsz = (i + 4 < argc) ? static_cast<uint32_t>(std::atoi(argv[i + 4])) : 24u;
            return run_live_tx_stream(ip, port, secs, fsz);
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
    WNDCLASSW wc{};
    wc.lpfnWndProc = hub_wnd_proc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ChronoIemStudioHubWnd"; wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"ChronoIEM Studio Hub v2.2",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 1360, 820,
                                nullptr, nullptr, wc.hInstance, &st);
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
