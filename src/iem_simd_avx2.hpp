/*
 * ChronoIEM — Isolated AVX2+FMA DSP Kernel Declarations
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#pragma once

#include <cstdint>

namespace ciem {
namespace simd {

/* Isolated AVX2+FMA float DSP kernels compiled ONLY in iem_simd_avx2.cpp (/arch:AVX2 / -mavx2 -mfma).
 * Call strictly behind ciem::simd::cpu_has_avx2_fma(). */

void asrc_eval32_avx2(
    const float *h0, const float *h1,
    const float *xl, const float *xr,
    float alpha, float beta,
    float &out_l, float &out_r) noexcept;

void asrc_eval8_avx2(
    const float *h0, const float *h1,
    const float *xl, const float *xr,
    float alpha, float beta,
    float &out_l, float &out_r) noexcept;

void server_mix_steady_avx2(
    const float *const *in_channels, uint32_t nch,
    const uint64_t active_mask[4],
    const float *cur_gain_l, const float *cur_gain_r,
    float *ol, float *or_, uint32_t frames) noexcept;

void server_mix_add_ch_avx2(
    const float *src, float tl, float tr,
    float *ol, float *or_, uint32_t frames) noexcept;

} /* namespace simd */
} /* namespace ciem */
