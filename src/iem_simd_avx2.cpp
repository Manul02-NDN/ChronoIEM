/*
 * ChronoIEM — Isolated AVX2+FMA DSP Kernels (compiled with per-file /arch:AVX2 / -mavx2 -mfma)
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 ChronoIEM / LanVid Contributors. Licensed under the MIT License.
 */
#include "iem_simd_avx2.hpp"

#if defined(__AVX2__)
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace ciem {
namespace simd {

void asrc_eval32_avx2(
    const float *h0, const float *h1,
    const float *xl, const float *xr,
    float alpha, float beta,
    float &out_l, float &out_r) noexcept {
    const __m256 va = _mm256_set1_ps(alpha);
    const __m256 vb = _mm256_set1_ps(beta);
    __m256 acc_l = _mm256_setzero_ps();
    __m256 acc_r = _mm256_setzero_ps();
    for (uint32_t k = 0u; k < 32u; k += 8u) {
        const __m256 vh = _mm256_fmadd_ps(_mm256_load_ps(h1 + k), va, _mm256_mul_ps(_mm256_load_ps(h0 + k), vb));
        acc_l = _mm256_fmadd_ps(_mm256_loadu_ps(xl + k), vh, acc_l);
        acc_r = _mm256_fmadd_ps(_mm256_loadu_ps(xr + k), vh, acc_r);
    }
    alignas(32) float tl[8], tr[8];
    _mm256_store_ps(tl, acc_l);
    _mm256_store_ps(tr, acc_r);
    out_l = tl[0] + tl[1] + tl[2] + tl[3] + tl[4] + tl[5] + tl[6] + tl[7];
    out_r = tr[0] + tr[1] + tr[2] + tr[3] + tr[4] + tr[5] + tr[6] + tr[7];
}

void asrc_eval8_avx2(
    const float *h0, const float *h1,
    const float *xl, const float *xr,
    float alpha, float beta,
    float &out_l, float &out_r) noexcept {
    const __m256 vh = _mm256_fmadd_ps(_mm256_load_ps(h1), _mm256_set1_ps(alpha),
                                      _mm256_mul_ps(_mm256_load_ps(h0), _mm256_set1_ps(beta)));
    const __m256 ml = _mm256_mul_ps(_mm256_loadu_ps(xl), vh);
    const __m256 mr = _mm256_mul_ps(_mm256_loadu_ps(xr), vh);
    alignas(32) float tl[8], tr[8];
    _mm256_store_ps(tl, ml);
    _mm256_store_ps(tr, mr);
    out_l = (tl[0] + tl[1]) + (tl[2] + tl[3]) + (tl[4] + tl[5]) + (tl[6] + tl[7]);
    out_r = (tr[0] + tr[1]) + (tr[2] + tr[3]) + (tr[4] + tr[5]) + (tr[6] + tr[7]);
}

void server_mix_steady_avx2(
    const float *const *in_channels, uint32_t nch,
    const uint64_t active_mask[4],
    const float *cur_gain_l, const float *cur_gain_r,
    float *ol, float *or_, uint32_t frames) noexcept {
    const uint32_t vecs = frames >> 3; /* 6, 3, or 2 YMM vectors */
    __m256 acc_l[6], acc_r[6];
    for (uint32_t v = 0u; v < vecs; ++v) {
        acc_l[v] = _mm256_setzero_ps();
        acc_r[v] = _mm256_setzero_ps();
    }
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t mask = active_mask[w];
        while (mask != 0u) {
#if defined(_MSC_VER)
            unsigned long bit = 0;
            _BitScanForward64(&bit, mask);
#else
            const unsigned long bit = static_cast<unsigned long>(__builtin_ctzll(mask));
#endif
            mask &= (mask - 1u);
            const uint32_t c = (w << 6) + static_cast<uint32_t>(bit);
            if (c >= nch || !in_channels[c]) continue;
            const float *src = in_channels[c];
            const __m256 vgl = _mm256_set1_ps(cur_gain_l[c]);
            const __m256 vgr = _mm256_set1_ps(cur_gain_r[c]);
            for (uint32_t v = 0u; v < vecs; ++v) {
                const __m256 vs = _mm256_loadu_ps(src + (v << 3));
                acc_l[v] = _mm256_fmadd_ps(vs, vgl, acc_l[v]);
                acc_r[v] = _mm256_fmadd_ps(vs, vgr, acc_r[v]);
            }
        }
    }
    for (uint32_t v = 0u; v < vecs; ++v) {
        _mm256_storeu_ps(ol + (v << 3), acc_l[v]);
        _mm256_storeu_ps(or_ + (v << 3), acc_r[v]);
    }
}

void server_mix_add_ch_avx2(
    const float *src, float tl, float tr,
    float *ol, float *or_, uint32_t frames) noexcept {
    uint32_t i = 0u;
    const __m256 vgl = _mm256_set1_ps(tl);
    const __m256 vgr = _mm256_set1_ps(tr);
    for (; i + 8u <= frames; i += 8u) {
        const __m256 vs = _mm256_loadu_ps(src + i);
        _mm256_storeu_ps(ol + i, _mm256_fmadd_ps(vs, vgl, _mm256_loadu_ps(ol + i)));
        _mm256_storeu_ps(or_ + i, _mm256_fmadd_ps(vs, vgr, _mm256_loadu_ps(or_ + i)));
    }
    for (; i < frames; ++i) {
        const float s = src[i];
        ol[i] += s * tl;
        or_[i] += s * tr;
    }
}

} /* namespace simd */
} /* namespace ciem */

#endif /* defined(__AVX2__) */
