/*
 * ChronoIEM v2.0 — Clean C99 Mobile & Cross-Platform Client ABI
 * Designed for direct zero-overhead binding into Android NDK (<aaudio/AAudio.h> EXCLUSIVE MMAP)
 * and iOS AudioUnit (RemoteIO 64-smp) with strictly rt_alloc == 0 inside audio callbacks.
 * 100% Sovereign MIT License. Zero third-party dependencies.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#ifndef CHRONO_IEM_C_API_H
#define CHRONO_IEM_C_API_H

#include "chrono_iem/cmon2_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ChronoIemClientHandle ChronoIemClientHandle;

typedef struct ChronoIemTelemetry {
    float    frame_ms;
    float    net_oneway_ms;
    float    jitter_buf_ms;
    float    dac_hw_ms;
    float    total_iem_ms;
    float    pll_ppm_offset;
    uint32_t buf_fill_samples;
    uint32_t packets_received;
    uint32_t packets_recovered_dup;
    uint32_t packets_recovered_fec;
    uint32_t packets_plc_concealed;
    uint32_t buffer_snaps;
    uint32_t buffer_slips;
    uint8_t  headphone_status; /* Cmon2HeadphoneStatus */
    uint8_t  bluetooth_warning;
    uint8_t  talkback_active;
    uint8_t  reserved;
} ChronoIemTelemetry;

/* Lifecycle (non-RT) */
ChronoIemClientHandle *chrono_iem_client_create(uint32_t sample_rate,
                                                uint8_t bus_id,
                                                Cmon2LatencyProfile profile);
void chrono_iem_client_destroy(ChronoIemClientHandle *h);

void chrono_iem_client_set_profile(ChronoIemClientHandle *h, Cmon2LatencyProfile profile);
void chrono_iem_client_set_asrc_mode(ChronoIemClientHandle *h, Cmon2AsrcMode mode);
void chrono_iem_client_set_output_sample_rate(ChronoIemClientHandle *h, uint32_t output_sample_rate);
void chrono_iem_client_set_target_fill(ChronoIemClientHandle *h, uint32_t target_smp, uint32_t max_cap_smp);
void chrono_iem_client_set_dac_hw_ms(ChronoIemClientHandle *h, float dac_hw_ms);
void chrono_iem_client_set_net_oneway_ms(ChronoIemClientHandle *h, float net_oneway_ms);
void chrono_iem_client_set_headphone_status(ChronoIemClientHandle *h, Cmon2HeadphoneStatus st);

/* Network packet ingestion (network thread or simulator — strictly lock-free SPSC, rt_alloc == 0) */
int chrono_iem_client_ingest_packet(ChronoIemClientHandle *h,
                                    const uint8_t *packet_bytes,
                                    size_t packet_len,
                                    uint64_t rx_mono_ns);

/* Hard-RT Audio Output Callback (AAudio / RemoteIO — STRICTLY rt_alloc == 0, 0 mutexes!) */
void chrono_iem_client_render_audio_rt(ChronoIemClientHandle *h,
                                       float *out_l,
                                       float *out_r,
                                       uint32_t frames);

/* Talent PTT Talkback Return (Phone -> Engineer PFL, strictly rt_alloc == 0) */
void chrono_iem_client_set_ptt_talkback(ChronoIemClientHandle *h, int active);
int  chrono_iem_client_push_talkback_mic(ChronoIemClientHandle *h,
                                         const float *mono_in,
                                         uint32_t frames,
                                         const uint8_t key16[16],
                                         uint8_t *out_pkt,
                                         size_t out_cap);

/* Seamless Wi-Fi AP Roaming & Socket Re-Anchor (< 3 ms, 16-sample overlap, rt_alloc == 0) */
void chrono_iem_client_notify_wifi_roam(ChronoIemClientHandle *h, float new_rtt_ms);

/* Snapshot telemetry (lock-free read for mobile 60-120 FPS UI) */
void chrono_iem_client_get_telemetry(const ChronoIemClientHandle *h, ChronoIemTelemetry *out);

#ifdef __cplusplus
}
#endif

#endif /* CHRONO_IEM_C_API_H */
