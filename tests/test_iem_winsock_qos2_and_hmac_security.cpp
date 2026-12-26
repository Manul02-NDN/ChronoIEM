/*
 * ChronoIEM v2.0 Certification Test 3: Live OS UDP Loopback, Windows QoS2 (WMM AC_VO),
 * CTRL_DISCOVER, 10 ms RADIO_AWAKE_HEARTBEAT, HMAC-SHA256-64 Anti-Replay, RBAC Bus Lock & BT Warning
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_client.hpp"
#include "iem_crypto.hpp"
#include "iem_server.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

int main() {
    int failures = 0;
    constexpr uint16_t kAudPort = 50220u;
    constexpr uint16_t kCtlPort = 50221u;

    chrono::iem::ChronoIemServer srv(48000u, 48u);
    const uint8_t key0[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    const uint8_t key1[16] = { 21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36 };
    srv.set_bus_key(0u, key0);
    srv.set_bus_key(1u, key1);

    if (!srv.start_network(kAudPort, kCtlPort)) {
        std::fprintf(stderr, "FAIL: srv.start_network\n");
        return 1;
    }
    const auto qos = srv.qos_status();

    /* Open local client UDP control socket */
    auto csock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons(kCtlPort);

    /* 1. CTRL_DISCOVER_REQ -> CTRL_DISCOVER_RESP */
    uint8_t disc[8] = { 'C','M','N','2', 2u, CMON2_CTRL_DISCOVER_REQ, 0u, 0u };
    ::sendto(csock, reinterpret_cast<const char *>(disc), sizeof(disc), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    uint8_t rbuf[64]{};
    sockaddr_in from{};
    socklen_t flen = sizeof(from);
    const int dn = ::recvfrom(csock, reinterpret_cast<char *>(rbuf), sizeof(rbuf), 0, reinterpret_cast<sockaddr *>(&from), &flen);
    if (dn < 8 || rbuf[5] != CMON2_CTRL_DISCOVER_RESP) {
        std::fprintf(stderr, "FAIL: CTRL_DISCOVER_RESP not received\n");
        ++failures;
    }

    /* 2. 10 ms RADIO_AWAKE_HEARTBEAT with Bluetooth Warning */
    Cmon2RadioHeartbeat hb{};
    hb.magic[0] = 'C'; hb.magic[1] = 'M'; hb.magic[2] = 'N'; hb.magic[3] = '2';
    hb.version = CMON2_VERSION;
    hb.opcode  = CMON2_CTRL_RADIO_AWAKE_HEARTBEAT;
    hb.bus_id  = 0u;
    hb.headphone_status = CMON2_HP_BLUETOOTH_WARN;
    hb.client_tx_ns_64 = 123456789u;
    ::sendto(csock, reinterpret_cast<const char *>(&hb), sizeof(hb), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (srv.heartbeats_received() < 1u || !srv.peer(0u).bluetooth_warn) {
        std::fprintf(stderr, "FAIL: heartbeat or bluetooth warning not detected\n");
        ++failures;
    }

    /* 3. Valid HMAC command for Bus 0 -> accepted */
    auto send_signed_mix = [&](uint8_t bus, uint64_t nonce, const uint8_t key[16], bool tamper) {
        std::vector<uint8_t> pkt(sizeof(Cmon2CtrlHeader) + sizeof(Cmon2ChannelMixPayload), 0u);
        Cmon2CtrlHeader h{};
        h.magic[0]='C'; h.magic[1]='M'; h.magic[2]='N'; h.magic[3]='2';
        h.version = CMON2_VERSION; h.opcode = CMON2_CTRL_SET_CHANNEL_MIX; h.bus_id = bus; h.nonce_64 = nonce;
        Cmon2ChannelMixPayload body{ 3u, 0u, 0u, -3.0f, 0.25f };
        std::memcpy(pkt.data(), &h, sizeof(h));
        std::memcpy(pkt.data() + sizeof(h), &body, sizeof(body));
        h.hmac_64 = chrono::iem::hmac_sha256_64(key, 16u, pkt.data(), 16u, pkt.data() + sizeof(h), sizeof(body));
        if (tamper) h.hmac_64 ^= 0x1u;
        std::memcpy(pkt.data(), &h, sizeof(h));
        ::sendto(csock, reinterpret_cast<const char *>(pkt.data()), static_cast<int>(pkt.size()), 0,
                 reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    };

    send_signed_mix(0u, 1u, key0, false); /* valid */
    send_signed_mix(0u, 2u, key0, true);  /* forged HMAC -> rejected */
    send_signed_mix(0u, 3u, key1, false); /* Musician #2 (key1) tries to hijack Musician #1 (bus 0) -> RBAC rejected! */
    send_signed_mix(0u, 1u, key0, false); /* replay nonce 1 -> rejected */

    if (srv.auth_rejected_count() < 2u || srv.rbac_rejected_count() < 1u) {
        std::fprintf(stderr, "FAIL: security counters auth_rej=%u rbac_rej=%u\n",
                     srv.auth_rejected_count(), srv.rbac_rejected_count());
        ++failures;
    }

    const std::string qr = chrono::iem::build_pairing_qr_uri("127.0.0.1", kCtlPort, 0u, key0, "Stage5GHz");
    if (qr.rfind("chronoiem://127.0.0.1:50221?bus=0&key=", 0) != 0) ++failures;

#if defined(_WIN32)
    ::closesocket(csock);
#else
    ::close(csock);
#endif
    srv.stop_network();

    std::printf("IEM_QOS2_SECURITY backend=\"%s\" qos2_handle=%d qos2_flow=%d dscp_tos=%d hb=%u bt_warn=%d auth_rej=%u rbac_rej=%u failures=%d\n",
                qos.backend_name.c_str(), qos.qos2_handle_ok ? 1 : 0, qos.qos2_flow_ok ? 1 : 0,
                qos.dscp_tos_ok ? 1 : 0, srv.heartbeats_received(), srv.peer(0u).bluetooth_warn ? 1 : 0,
                srv.auth_rejected_count(), srv.rbac_rejected_count(), failures);
    return failures == 0 ? 0 : 1;
}
