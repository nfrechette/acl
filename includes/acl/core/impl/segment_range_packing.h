#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2026 Nicholas Frechette & Animation Compression Library contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
////////////////////////////////////////////////////////////////////////////////

#include "acl/version.h"
#include "acl/core/error.h"
#include "acl/core/memory_utils.h"
#include "acl/core/impl/bit_cast.impl.h"
#include "acl/core/impl/compiler_utils.h"

#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <cstdint>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		// Segment range reduction format for compressed_tracks_version16::v02_03_99_0 and later (9/7 scl_sq):
		// Each component stores 16 bits packed as: (min_u9 << 7) | extent_u7
		//   - min_u9    in [0, 511]: decoded as M = float(min_u9) * (1.0F / 511.0F)
		//   - extent_u7 in [0, 127]: decoded as E = float((511 - min_u9) * (extent_u7 * extent_u7)) * (1.0F / (511.0F * 127.0F * 127.0F))
		// The integer product (511 - min_u9) * (extent_u7 * extent_u7) is at most 8,241,919 (< 2^23),
		// so float conversion is exact and does not depend on FMA contraction.
		constexpr uint32_t k_segment_range_min_num_bits = 9U;
		constexpr uint32_t k_segment_range_extent_num_bits = 7U;
		constexpr uint32_t k_segment_range_min_max_value = (1U << k_segment_range_min_num_bits) - 1U;		// 511U
		constexpr uint32_t k_segment_range_extent_max_value = (1U << k_segment_range_extent_num_bits) - 1U;	// 127U
		constexpr float k_segment_range_min_max_value_flt = float(k_segment_range_min_max_value);			// 511.0F
		constexpr float k_segment_range_extent_max_value_flt = float(k_segment_range_extent_max_value);		// 127.0F
		constexpr float k_segment_range_min_inv_scale = 1.0F / k_segment_range_min_max_value_flt;
		constexpr float k_segment_range_extent_scale = k_segment_range_min_max_value_flt * k_segment_range_extent_max_value_flt * k_segment_range_extent_max_value_flt;
		constexpr float k_segment_range_extent_inv_scale = 1.0F / k_segment_range_extent_scale;

		// Unpacks a single 9/7 scl_sq component from its 16-bit representation.
		inline void unpack_segment_range_scalar_9_7(uint16_t packed, float& out_min, float& out_extent)
		{
			const uint32_t min_u9 = uint32_t(packed) >> k_segment_range_extent_num_bits;
			const uint32_t extent_u7 = uint32_t(packed) & k_segment_range_extent_max_value;

			out_min = float(min_u9) * k_segment_range_min_inv_scale;
			out_extent = float((k_segment_range_min_max_value - min_u9) * (extent_u7 * extent_u7)) * k_segment_range_extent_inv_scale;
		}

		// Quantizes a normalized [range_min, range_max] interval in [0.0F, 1.0F] to the 9/7 scl_sq format.
		// Writes the exact decoded float values to out_min and out_extent and returns the 16-bit packed value.
		// Guarantees out_min <= range_min and out_min + out_extent >= range_max for all inputs in [0.0F, 1.0F].
		inline uint16_t quantize_segment_range_scalar_9_7(float range_min, float range_max, float& out_min, float& out_extent)
		{
			ACL_ASSERT(range_min <= range_max, "Expected range_min <= range_max");

			// Quantize min downward so that decoded_min <= range_min
			const float scaled_min = range_min * k_segment_range_min_max_value_flt;
			uint32_t min_u9 = uint32_t(rtm::scalar_clamp(rtm::scalar_floor(scaled_min), 0.0F, k_segment_range_min_max_value_flt));
			float decoded_min = float(min_u9) * k_segment_range_min_inv_scale;
			if (decoded_min > range_min && min_u9 > 0U)
			{
				--min_u9;
				decoded_min = float(min_u9) * k_segment_range_min_inv_scale;
			}

			if (min_u9 == k_segment_range_min_max_value)
			{
				out_min = decoded_min;
				out_extent = 0.0F;
				return uint16_t(min_u9 << k_segment_range_extent_num_bits);
			}

			// Quantize extent upward so that decoded_min + decoded_extent >= range_max
			const float range_extent = rtm::scalar_max(range_max - decoded_min, 0.0F);
			const uint32_t remaining_u9 = k_segment_range_min_max_value - min_u9;
			const float extent_sq = (range_extent * k_segment_range_extent_scale) / float(remaining_u9);
			uint32_t extent_u7 = uint32_t(rtm::scalar_clamp(rtm::scalar_ceil(rtm::scalar_sqrt(rtm::scalar_max(extent_sq, 0.0F))), 0.0F, k_segment_range_extent_max_value_flt));
			float decoded_extent = float(remaining_u9 * (extent_u7 * extent_u7)) * k_segment_range_extent_inv_scale;

			// Tighten by 1 when ceil overestimates due to float rounding
			if (extent_u7 > 0U)
			{
				const uint32_t prev_extent_u7 = extent_u7 - 1U;
				const float prev_decoded_extent = float(remaining_u9 * (prev_extent_u7 * prev_extent_u7)) * k_segment_range_extent_inv_scale;
				if (decoded_min + prev_decoded_extent >= range_max)
				{
					extent_u7 = prev_extent_u7;
					decoded_extent = prev_decoded_extent;
				}
			}

			if (decoded_min + decoded_extent < range_max)
			{
				if (extent_u7 < k_segment_range_extent_max_value)
				{
					++extent_u7;
					decoded_extent = float(remaining_u9 * (extent_u7 * extent_u7)) * k_segment_range_extent_inv_scale;
				}
				else if (min_u9 > 0U)
				{
					// For min_u9 in {468, 484, 500} at extent_u7 == 127, decoded_min + decoded_extent
					// rounds 1 ULP below 1.0F. Lowering min_u9 by 1 ensures decoded_min + decoded_extent == 1.0F.
					--min_u9;
					decoded_min = float(min_u9) * k_segment_range_min_inv_scale;
					decoded_extent = float((k_segment_range_min_max_value - min_u9) * (extent_u7 * extent_u7)) * k_segment_range_extent_inv_scale;
				}
			}

			out_min = decoded_min;
			out_extent = decoded_extent;
			return uint16_t((min_u9 << k_segment_range_extent_num_bits) | extent_u7);
		}

		// Packs an already-quantized 9/7 scl_sq (range_min, range_extent) pair into 16 bits.
		// Recovers the exact (min_u9, extent_u7) integers for every valid decoded pair.
		inline uint16_t pack_segment_range_scalar_9_7(float range_min, float range_extent)
		{
			const float scaled_min = range_min * k_segment_range_min_max_value_flt;
			const uint32_t min_u9 = uint32_t(rtm::scalar_clamp(rtm::scalar_floor(scaled_min + 0.5F), 0.0F, k_segment_range_min_max_value_flt));

			if (min_u9 == k_segment_range_min_max_value)
				return uint16_t(min_u9 << k_segment_range_extent_num_bits);

			const uint32_t remaining_u9 = k_segment_range_min_max_value - min_u9;
			const float extent_sq = (range_extent * k_segment_range_extent_scale) / float(remaining_u9);
			const uint32_t extent_u7 = uint32_t(rtm::scalar_clamp(rtm::scalar_floor(rtm::scalar_sqrt(rtm::scalar_max(extent_sq, 0.0F)) + 0.5F), 0.0F, k_segment_range_extent_max_value_flt));

			return uint16_t((min_u9 << k_segment_range_extent_num_bits) | extent_u7);
		}

		// Packs 3 already-quantized 9/7 scl_sq components (x, y, z) into 3 uint16_t values.
		inline void RTM_SIMD_CALL pack_segment_range_vector3_9_7(rtm::vector4f_arg0 range_min, rtm::vector4f_arg1 range_extent, uint16_t out_packed[3])
		{
			out_packed[0] = pack_segment_range_scalar_9_7(rtm::vector_get_x(range_min), rtm::vector_get_x(range_extent));
			out_packed[1] = pack_segment_range_scalar_9_7(rtm::vector_get_y(range_min), rtm::vector_get_y(range_extent));
			out_packed[2] = pack_segment_range_scalar_9_7(rtm::vector_get_z(range_min), rtm::vector_get_z(range_extent));
		}

		// Unpacks 4 AoS 9/7 scl_sq components from a packed 16-bit SIMD register (lanes 0..3).
#if defined(RTM_SSE2_INTRINSICS)
		RTM_FORCE_INLINE void unpack_segment_range_packed_u16x4_9_7(__m128i packed_u16, rtm::vector4f& out_min, rtm::vector4f& out_extent)
		{
			const __m128i zero = _mm_setzero_si128();
			const __m128i min_u16 = _mm_srli_epi16(packed_u16, 7);
			const __m128i extent_u16 = _mm_and_si128(packed_u16, _mm_set1_epi16(0x007F));

			const __m128i min_u32 = _mm_unpacklo_epi16(min_u16, zero);

			const __m128i rem_u16 = _mm_sub_epi16(_mm_set1_epi16(511), min_u16);
			const __m128i extent_sq_u16 = _mm_mullo_epi16(extent_u16, extent_u16);
			const __m128i prod_lo_u16 = _mm_mullo_epi16(rem_u16, extent_sq_u16);
			const __m128i prod_hi_u16 = _mm_mulhi_epu16(rem_u16, extent_sq_u16);
			const __m128i extent_u32 = _mm_unpacklo_epi16(prod_lo_u16, prod_hi_u16);

			out_min = _mm_mul_ps(_mm_cvtepi32_ps(min_u32), _mm_set_ps1(k_segment_range_min_inv_scale));
			out_extent = _mm_mul_ps(_mm_cvtepi32_ps(extent_u32), _mm_set_ps1(k_segment_range_extent_inv_scale));
		}
#elif defined(RTM_NEON_INTRINSICS)
		RTM_FORCE_INLINE void unpack_segment_range_packed_u16x4_9_7(uint16x4_t packed_u16, rtm::vector4f& out_min, rtm::vector4f& out_extent)
		{
			const uint16x4_t min_u16 = vshr_n_u16(packed_u16, 7);
			const uint16x4_t extent_u16 = vand_u16(packed_u16, vdup_n_u16(0x007FU));

			const uint32x4_t min_u32 = vmovl_u16(min_u16);

			const uint16x4_t rem_u16 = vsub_u16(vdup_n_u16(511U), min_u16);
			const uint16x4_t extent_sq_u16 = vmul_u16(extent_u16, extent_u16);
			const uint32x4_t extent_u32 = vmull_u16(rem_u16, extent_sq_u16);

			out_min = vmulq_n_f32(vcvtq_f32_u32(min_u32), k_segment_range_min_inv_scale);
			out_extent = vmulq_n_f32(vcvtq_f32_u32(extent_u32), k_segment_range_extent_inv_scale);
		}
#elif defined(RTM_WASM128_INTRINSICS)
		RTM_FORCE_INLINE void unpack_segment_range_packed_u16x4_9_7(v128_t packed_u16, rtm::vector4f& out_min, rtm::vector4f& out_extent)
		{
			const v128_t min_u16 = wasm_u16x8_shr(packed_u16, 7);
			const v128_t extent_u16 = wasm_v128_and(packed_u16, wasm_u16x8_splat(0x007FU));

			const v128_t min_u32 = wasm_u32x4_extend_low_u16x8(min_u16);

			const v128_t rem_u16 = wasm_i16x8_sub(wasm_u16x8_splat(511U), min_u16);
			const v128_t extent_sq_u16 = wasm_i16x8_mul(extent_u16, extent_u16);
			const v128_t extent_u32 = wasm_u32x4_extmul_low_u16x8(rem_u16, extent_sq_u16);

			out_min = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(min_u32), wasm_f32x4_splat(k_segment_range_min_inv_scale));
			out_extent = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(extent_u32), wasm_f32x4_splat(k_segment_range_extent_inv_scale));
		}
#endif

		// Unpacks 3 AoS 9/7 scl_sq components (6 bytes: px, py, pz as little-endian uint16_t).
		// Assumes segment_range_data has at least 8 readable bytes.
		inline RTM_DISABLE_SECURITY_COOKIE_CHECK void unpack_segment_range_vector3_9_7_unsafe(
			const uint8_t* segment_range_data,
			rtm::vector4f& out_min,
			rtm::vector4f& out_extent)
		{
#if defined(RTM_SSE2_INTRINSICS)
			const __m128i packed_u16 = _mm_loadl_epi64(bit_cast<const __m128i*>(segment_range_data));
			unpack_segment_range_packed_u16x4_9_7(packed_u16, out_min, out_extent);
#elif defined(RTM_NEON_INTRINSICS)
			const uint16x4_t packed_u16 = vreinterpret_u16_u8(vld1_u8(segment_range_data));
			unpack_segment_range_packed_u16x4_9_7(packed_u16, out_min, out_extent);
#elif defined(RTM_WASM128_INTRINSICS)
			const v128_t packed_u16 = wasm_v128_load64_zero(segment_range_data);
			unpack_segment_range_packed_u16x4_9_7(packed_u16, out_min, out_extent);
#else
			float min_x;
			float min_y;
			float min_z;
			float extent_x;
			float extent_y;
			float extent_z;
			unpack_segment_range_scalar_9_7(unaligned_load<uint16_t>(segment_range_data + 0U), min_x, extent_x);
			unpack_segment_range_scalar_9_7(unaligned_load<uint16_t>(segment_range_data + 2U), min_y, extent_y);
			unpack_segment_range_scalar_9_7(unaligned_load<uint16_t>(segment_range_data + 4U), min_z, extent_z);
			out_min = rtm::vector_set(min_x, min_y, min_z, 0.0F);
			out_extent = rtm::vector_set(extent_x, extent_y, extent_z, 0.0F);
#endif
		}

		// Unpacks a 24-byte rotation SoA group of 4 bones in 9/7 scl_sq format.
		// Layout: x_lo[4], y_lo[4], z_lo[4], x_hi[4], y_hi[4], z_hi[4]
		// Each bone uses one byte per 4-byte lane so variable and constant bit rate tracks
		// in the same group do not overlap.
		// Assumes segment_range_data has at least 28 readable bytes (guaranteed by buffer padding).
		inline RTM_DISABLE_SECURITY_COOKIE_CHECK void unpack_segment_range_group_9_7(
			const uint8_t* segment_range_data,
			rtm::vector4f& out_min_xxxx,
			rtm::vector4f& out_min_yyyy,
			rtm::vector4f& out_min_zzzz,
			rtm::vector4f& out_extent_xxxx,
			rtm::vector4f& out_extent_yyyy,
			rtm::vector4f& out_extent_zzzz)
		{
#if defined(RTM_SSE2_INTRINSICS)
			const __m128i lo_xyz = _mm_loadu_si128(bit_cast<const __m128i*>(segment_range_data));
			const __m128i hi_xyz = _mm_loadu_si128(bit_cast<const __m128i*>(segment_range_data + 12));

			// Interleave low and high bytes into packed uint16_t lanes:
			// px_py_u16 = [px0, px1, px2, px3, py0, py1, py2, py3]
			// pz_u16    = [pz0, pz1, pz2, pz3, ...]
			const __m128i px_py_u16 = _mm_unpacklo_epi8(lo_xyz, hi_xyz);
			const __m128i pz_u16 = _mm_unpackhi_epi8(lo_xyz, hi_xyz);

			const __m128i zero = _mm_setzero_si128();
			const __m128i extent_mask = _mm_set1_epi16(0x007F);
			const __m128i min_max_u16 = _mm_set1_epi16(511);

			const __m128i min_xy_u16 = _mm_srli_epi16(px_py_u16, 7);
			const __m128i min_z_u16 = _mm_srli_epi16(pz_u16, 7);

			const __m128i ext_xy_u16 = _mm_and_si128(px_py_u16, extent_mask);
			const __m128i ext_z_u16 = _mm_and_si128(pz_u16, extent_mask);

			const __m128i rem_xy_u16 = _mm_sub_epi16(min_max_u16, min_xy_u16);
			const __m128i rem_z_u16 = _mm_sub_epi16(min_max_u16, min_z_u16);

			const __m128i ext_sq_xy_u16 = _mm_mullo_epi16(ext_xy_u16, ext_xy_u16);
			const __m128i ext_sq_z_u16 = _mm_mullo_epi16(ext_z_u16, ext_z_u16);

			const __m128i prod_lo_xy_u16 = _mm_mullo_epi16(rem_xy_u16, ext_sq_xy_u16);
			const __m128i prod_hi_xy_u16 = _mm_mulhi_epu16(rem_xy_u16, ext_sq_xy_u16);

			const __m128i prod_lo_z_u16 = _mm_mullo_epi16(rem_z_u16, ext_sq_z_u16);
			const __m128i prod_hi_z_u16 = _mm_mulhi_epu16(rem_z_u16, ext_sq_z_u16);

			const __m128i min_xxxx_u32 = _mm_unpacklo_epi16(min_xy_u16, zero);
			const __m128i min_yyyy_u32 = _mm_unpackhi_epi16(min_xy_u16, zero);
			const __m128i min_zzzz_u32 = _mm_unpacklo_epi16(min_z_u16, zero);

			const __m128i ext_xxxx_u32 = _mm_unpacklo_epi16(prod_lo_xy_u16, prod_hi_xy_u16);
			const __m128i ext_yyyy_u32 = _mm_unpackhi_epi16(prod_lo_xy_u16, prod_hi_xy_u16);
			const __m128i ext_zzzz_u32 = _mm_unpacklo_epi16(prod_lo_z_u16, prod_hi_z_u16);

			const __m128 min_inv_scale = _mm_set_ps1(k_segment_range_min_inv_scale);
			const __m128 ext_inv_scale = _mm_set_ps1(k_segment_range_extent_inv_scale);

			out_min_xxxx = _mm_mul_ps(_mm_cvtepi32_ps(min_xxxx_u32), min_inv_scale);
			out_min_yyyy = _mm_mul_ps(_mm_cvtepi32_ps(min_yyyy_u32), min_inv_scale);
			out_min_zzzz = _mm_mul_ps(_mm_cvtepi32_ps(min_zzzz_u32), min_inv_scale);

			out_extent_xxxx = _mm_mul_ps(_mm_cvtepi32_ps(ext_xxxx_u32), ext_inv_scale);
			out_extent_yyyy = _mm_mul_ps(_mm_cvtepi32_ps(ext_yyyy_u32), ext_inv_scale);
			out_extent_zzzz = _mm_mul_ps(_mm_cvtepi32_ps(ext_zzzz_u32), ext_inv_scale);
#elif defined(RTM_NEON_INTRINSICS)
			const uint8x16_t lo_xyz = vld1q_u8(segment_range_data);
			const uint8x16_t hi_xyz = vld1q_u8(segment_range_data + 12);

	#if defined(RTM_NEON64_INTRINSICS)
			const uint16x8_t px_py_u16 = vreinterpretq_u16_u8(vzip1q_u8(lo_xyz, hi_xyz));
			const uint16x4_t pz_u16 = vget_low_u16(vreinterpretq_u16_u8(vzip2q_u8(lo_xyz, hi_xyz)));
	#else
			const uint8x8x2_t px_py_u8 = vzip_u8(vget_low_u8(lo_xyz), vget_low_u8(hi_xyz));
			const uint8x8x2_t pz_u8 = vzip_u8(vget_high_u8(lo_xyz), vget_high_u8(hi_xyz));
			const uint16x8_t px_py_u16 = vreinterpretq_u16_u8(vcombine_u8(px_py_u8.val[0], px_py_u8.val[1]));
			const uint16x4_t pz_u16 = vreinterpret_u16_u8(pz_u8.val[0]);
	#endif

			const uint16x8_t extent_mask_q = vdupq_n_u16(0x007FU);
			const uint16x8_t min_max_q = vdupq_n_u16(511U);

			const uint16x8_t min_xy_u16 = vshrq_n_u16(px_py_u16, 7);
			const uint16x4_t min_z_u16 = vshr_n_u16(pz_u16, 7);

			const uint16x8_t ext_xy_u16 = vandq_u16(px_py_u16, extent_mask_q);
			const uint16x4_t ext_z_u16 = vand_u16(pz_u16, vget_low_u16(extent_mask_q));

			const uint16x8_t rem_xy_u16 = vsubq_u16(min_max_q, min_xy_u16);
			const uint16x4_t rem_z_u16 = vsub_u16(vget_low_u16(min_max_q), min_z_u16);

			const uint16x8_t ext_sq_xy_u16 = vmulq_u16(ext_xy_u16, ext_xy_u16);
			const uint16x4_t ext_sq_z_u16 = vmul_u16(ext_z_u16, ext_z_u16);

			const uint32x4_t min_xxxx_u32 = vmovl_u16(vget_low_u16(min_xy_u16));
			const uint32x4_t min_yyyy_u32 = vmovl_u16(vget_high_u16(min_xy_u16));
			const uint32x4_t min_zzzz_u32 = vmovl_u16(min_z_u16);

			const uint32x4_t ext_xxxx_u32 = vmull_u16(vget_low_u16(rem_xy_u16), vget_low_u16(ext_sq_xy_u16));
			const uint32x4_t ext_yyyy_u32 = vmull_u16(vget_high_u16(rem_xy_u16), vget_high_u16(ext_sq_xy_u16));
			const uint32x4_t ext_zzzz_u32 = vmull_u16(rem_z_u16, ext_sq_z_u16);

			out_min_xxxx = vmulq_n_f32(vcvtq_f32_u32(min_xxxx_u32), k_segment_range_min_inv_scale);
			out_min_yyyy = vmulq_n_f32(vcvtq_f32_u32(min_yyyy_u32), k_segment_range_min_inv_scale);
			out_min_zzzz = vmulq_n_f32(vcvtq_f32_u32(min_zzzz_u32), k_segment_range_min_inv_scale);

			out_extent_xxxx = vmulq_n_f32(vcvtq_f32_u32(ext_xxxx_u32), k_segment_range_extent_inv_scale);
			out_extent_yyyy = vmulq_n_f32(vcvtq_f32_u32(ext_yyyy_u32), k_segment_range_extent_inv_scale);
			out_extent_zzzz = vmulq_n_f32(vcvtq_f32_u32(ext_zzzz_u32), k_segment_range_extent_inv_scale);
#elif defined(RTM_WASM128_INTRINSICS)
			const v128_t v0 = wasm_v128_load(segment_range_data);
			const v128_t v1 = wasm_v128_load64_zero(segment_range_data + 16);

			const v128_t px_py_u16 = wasm_i8x16_shuffle(v0, v1, 0, 12, 1, 13, 2, 14, 3, 15, 4, 16, 5, 17, 6, 18, 7, 19);
			const v128_t pz_u16 = wasm_i8x16_shuffle(v0, v1, 8, 20, 9, 21, 10, 22, 11, 23, 24, 24, 24, 24, 24, 24, 24, 24);

			const v128_t extent_mask = wasm_u16x8_splat(0x007FU);
			const v128_t min_max = wasm_u16x8_splat(511U);

			const v128_t min_xy_u16 = wasm_u16x8_shr(px_py_u16, 7);
			const v128_t min_z_u16 = wasm_u16x8_shr(pz_u16, 7);

			const v128_t ext_xy_u16 = wasm_v128_and(px_py_u16, extent_mask);
			const v128_t ext_z_u16 = wasm_v128_and(pz_u16, extent_mask);

			const v128_t rem_xy_u16 = wasm_i16x8_sub(min_max, min_xy_u16);
			const v128_t rem_z_u16 = wasm_i16x8_sub(min_max, min_z_u16);

			const v128_t ext_sq_xy_u16 = wasm_i16x8_mul(ext_xy_u16, ext_xy_u16);
			const v128_t ext_sq_z_u16 = wasm_i16x8_mul(ext_z_u16, ext_z_u16);

			const v128_t min_xxxx_u32 = wasm_u32x4_extend_low_u16x8(min_xy_u16);
			const v128_t min_yyyy_u32 = wasm_u32x4_extend_high_u16x8(min_xy_u16);
			const v128_t min_zzzz_u32 = wasm_u32x4_extend_low_u16x8(min_z_u16);

			const v128_t ext_xxxx_u32 = wasm_u32x4_extmul_low_u16x8(rem_xy_u16, ext_sq_xy_u16);
			const v128_t ext_yyyy_u32 = wasm_u32x4_extmul_high_u16x8(rem_xy_u16, ext_sq_xy_u16);
			const v128_t ext_zzzz_u32 = wasm_u32x4_extmul_low_u16x8(rem_z_u16, ext_sq_z_u16);

			const v128_t min_inv_scale = wasm_f32x4_splat(k_segment_range_min_inv_scale);
			const v128_t ext_inv_scale = wasm_f32x4_splat(k_segment_range_extent_inv_scale);

			out_min_xxxx = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(min_xxxx_u32), min_inv_scale);
			out_min_yyyy = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(min_yyyy_u32), min_inv_scale);
			out_min_zzzz = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(min_zzzz_u32), min_inv_scale);

			out_extent_xxxx = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(ext_xxxx_u32), ext_inv_scale);
			out_extent_yyyy = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(ext_yyyy_u32), ext_inv_scale);
			out_extent_zzzz = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(ext_zzzz_u32), ext_inv_scale);
#else
			float min_x[4];
			float min_y[4];
			float min_z[4];
			float ext_x[4];
			float ext_y[4];
			float ext_z[4];

			for (uint32_t lane_index = 0U; lane_index < 4U; ++lane_index)
			{
				const uint16_t px = uint16_t(uint32_t(segment_range_data[0U + lane_index]) | (uint32_t(segment_range_data[12U + lane_index]) << 8U));
				const uint16_t py = uint16_t(uint32_t(segment_range_data[4U + lane_index]) | (uint32_t(segment_range_data[16U + lane_index]) << 8U));
				const uint16_t pz = uint16_t(uint32_t(segment_range_data[8U + lane_index]) | (uint32_t(segment_range_data[20U + lane_index]) << 8U));

				unpack_segment_range_scalar_9_7(px, min_x[lane_index], ext_x[lane_index]);
				unpack_segment_range_scalar_9_7(py, min_y[lane_index], ext_y[lane_index]);
				unpack_segment_range_scalar_9_7(pz, min_z[lane_index], ext_z[lane_index]);
			}

			out_min_xxxx = rtm::vector_load(min_x);
			out_min_yyyy = rtm::vector_load(min_y);
			out_min_zzzz = rtm::vector_load(min_z);

			out_extent_xxxx = rtm::vector_load(ext_x);
			out_extent_yyyy = rtm::vector_load(ext_y);
			out_extent_zzzz = rtm::vector_load(ext_z);
#endif
		}

		// Unpacks one rotation track from a 24-byte rotation SoA group in 9/7 scl_sq format.
		RTM_FORCE_INLINE RTM_DISABLE_SECURITY_COOKIE_CHECK void unpack_segment_range_single_rotation_9_7(
			const uint8_t* segment_range_data,
			uint32_t unpack_index,
			rtm::vector4f& out_min,
			rtm::vector4f& out_extent)
		{
			segment_range_data += unpack_index;

			const uint16_t px = uint16_t(uint32_t(segment_range_data[0U]) | (uint32_t(segment_range_data[12U]) << 8U));
			const uint16_t py = uint16_t(uint32_t(segment_range_data[4U]) | (uint32_t(segment_range_data[16U]) << 8U));
			const uint16_t pz = uint16_t(uint32_t(segment_range_data[8U]) | (uint32_t(segment_range_data[20U]) << 8U));

#if defined(RTM_SSE2_INTRINSICS)
			const __m128i packed_u16 = _mm_setr_epi16(static_cast<short>(px), static_cast<short>(py), static_cast<short>(pz), 0, 0, 0, 0, 0);
			unpack_segment_range_packed_u16x4_9_7(packed_u16, out_min, out_extent);
#elif defined(RTM_NEON_INTRINSICS)
			const uint64_t packed_u64 = uint64_t(px) | (uint64_t(py) << 16U) | (uint64_t(pz) << 32U);
			const uint16x4_t packed_u16 = vcreate_u16(packed_u64);
			unpack_segment_range_packed_u16x4_9_7(packed_u16, out_min, out_extent);
#elif defined(RTM_WASM128_INTRINSICS)
			const v128_t packed_u16 = wasm_u16x8_make(px, py, pz, 0U, 0U, 0U, 0U, 0U);
			unpack_segment_range_packed_u16x4_9_7(packed_u16, out_min, out_extent);
#else
			float min_x;
			float min_y;
			float min_z;
			float extent_x;
			float extent_y;
			float extent_z;
			unpack_segment_range_scalar_9_7(px, min_x, extent_x);
			unpack_segment_range_scalar_9_7(py, min_y, extent_y);
			unpack_segment_range_scalar_9_7(pz, min_z, extent_z);

			out_min = rtm::vector_set(min_x, min_y, min_z, 0.0F);
			out_extent = rtm::vector_set(extent_x, extent_y, extent_z, 0.0F);
#endif
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
