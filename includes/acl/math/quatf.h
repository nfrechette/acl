#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2020 Nicholas Frechette & Animation Compression Library contributors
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

/// \file
/// The quaternion functions that RTM does not have.

#include "acl/version.h"
#include "acl/core/error.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/memory_utils.h"

#include <rtm/mask4f.h>
#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <cstring>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	/// Interpolates linearly between two quaternions and does not normalize the result.
	/// The function negates `end` if necessary to interpolate along the shortest path.
	ACL_NO_DISCARD RTM_DISABLE_SECURITY_COOKIE_CHECK inline rtm::quatf RTM_SIMD_CALL quat_lerp_no_normalization(rtm::quatf_arg0 start, rtm::quatf_arg1 end, float alpha) RTM_NO_EXCEPT
	{
		using namespace rtm;

#if defined(RTM_SSE2_INTRINSICS)
		// Calculate the vector4 dot product: dot(start, end)
		__m128 dot;
#if defined(RTM_SSE4_INTRINSICS)
		// The dpps instruction isn't as accurate but we don't care here, we only need the sign of the
		// dot product. If both rotations are on opposite ends of the hypersphere, the result will be
		// very negative. If we are on the edge, the rotations are nearly opposite but not quite which
		// means that the linear interpolation here will have terrible accuracy to begin with. It is designed
		// for interpolating rotations that are reasonably close together. The bias check is mainly necessary
		// because the W component is often kept positive which flips the sign.
		// Using the dpps instruction reduces the number of registers that we need and helps the function get
		// inlined.
		dot = _mm_dp_ps(start, end, 0xFF);
#else
		{
			__m128 x2_y2_z2_w2 = _mm_mul_ps(start, end);
			__m128 z2_w2_0_0 = _mm_shuffle_ps(x2_y2_z2_w2, x2_y2_z2_w2, _MM_SHUFFLE(0, 0, 3, 2));
			__m128 x2z2_y2w2_0_0 = _mm_add_ps(x2_y2_z2_w2, z2_w2_0_0);
			__m128 y2w2_0_0_0 = _mm_shuffle_ps(x2z2_y2w2_0_0, x2z2_y2w2_0_0, _MM_SHUFFLE(0, 0, 0, 1));
			__m128 x2y2z2w2_0_0_0 = _mm_add_ps(x2z2_y2w2_0_0, y2w2_0_0_0);
			// Shuffle the dot product to all SIMD lanes, there is no _mm_and_ss and loading
			// the constant from memory with the 'and' instruction is faster, it uses fewer registers
			// and fewer instructions
			dot = _mm_shuffle_ps(x2y2z2w2_0_0_0, x2y2z2w2_0_0_0, _MM_SHUFFLE(0, 0, 0, 0));
		}
#endif

		// Calculate the bias, if the dot product is positive or zero, there is no bias
		// but if it is negative, we want to flip the 'end' rotation XYZW components
		__m128 bias = _mm_and_ps(dot, _mm_set_ps1(-0.0F));

		// Lerp the rotation after applying the bias
		// ((1.0 - alpha) * start) + (alpha * (end ^ bias)) == (start - alpha * start) + (alpha * (end ^ bias))
		__m128 alpha_ = _mm_set_ps1(alpha);
		__m128 interpolated_rotation = _mm_add_ps(_mm_sub_ps(start, _mm_mul_ps(alpha_, start)), _mm_mul_ps(alpha_, _mm_xor_ps(end, bias)));

		// Due to the interpolation, the result might not be anywhere near normalized!
		// Make sure to normalize afterwards before using
		return interpolated_rotation;
#elif defined (RTM_NEON64_INTRINSICS)
		// On ARM64 with NEON, we load 1.0 once and use it twice which is faster than
		// using a AND/XOR with the bias (same number of instructions)
		float dot = vector_dot(start, end);
		float bias = dot >= 0.0F ? 1.0F : -1.0F;

		// ((1.0 - alpha) * start) + (alpha * (end * bias)) == (start - alpha * start) + (alpha * (end * bias))
		vector4f interpolated_rotation = vector_mul_add(vector_mul(end, bias), alpha, vector_neg_mul_sub(start, alpha, start));

		// Due to the interpolation, the result might not be anywhere near normalized!
		// Make sure to normalize afterwards before using
		return interpolated_rotation;
#elif defined(RTM_NEON_INTRINSICS)
		// Calculate the vector4 dot product: dot(start, end)
		float32x4_t x2_y2_z2_w2 = vmulq_f32(start, end);
		float32x2_t x2_y2 = vget_low_f32(x2_y2_z2_w2);
		float32x2_t z2_w2 = vget_high_f32(x2_y2_z2_w2);
		float32x2_t x2z2_y2w2 = vadd_f32(x2_y2, z2_w2);
		float32x2_t x2y2z2w2 = vpadd_f32(x2z2_y2w2, x2z2_y2w2);

		// Calculate the bias, if the dot product is positive or zero, there is no bias
		// but if it is negative, we want to flip the 'end' rotation XYZW components
		// On ARM-v7-A, the AND/XOR trick is faster than the cmp/fsel
		uint32x2_t bias = vand_u32(vreinterpret_u32_f32(x2y2z2w2), vdup_n_u32(0x80000000));

		// Lerp the rotation after applying the bias
		// ((1.0 - alpha) * start) + (alpha * (end ^ bias)) == (start - alpha * start) + (alpha * (end ^ bias))
		float32x4_t end_biased = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(end), vcombine_u32(bias, bias)));
		float32x4_t interpolated_rotation = vmlaq_n_f32(vmlsq_n_f32(start, start, alpha), end_biased, alpha);

		// Due to the interpolation, the result might not be anywhere near normalized!
		// Make sure to normalize afterwards before using
		return interpolated_rotation;
#elif defined(RTM_WASM128_INTRINSICS)
		// Calculate the vector4 dot product: dot(start, end)
		// The result is in every SIMD lane
		const v128_t x2_y2_z2_w2 = wasm_f32x4_mul(start, end);
		const v128_t z2_w2_x2_y2 = wasm_i32x4_shuffle(x2_y2_z2_w2, x2_y2_z2_w2, 2, 3, 0, 1);
		const v128_t x2z2_y2w2_x2z2_y2w2 = wasm_f32x4_add(x2_y2_z2_w2, z2_w2_x2_y2);
		const v128_t y2w2_x2z2_y2w2_x2z2 = wasm_i32x4_shuffle(x2z2_y2w2_x2z2_y2w2, x2z2_y2w2_x2z2_y2w2, 1, 0, 3, 2);
		const v128_t dot = wasm_f32x4_add(x2z2_y2w2_x2z2_y2w2, y2w2_x2z2_y2w2_x2z2);

		// Calculate the bias, if the dot product is positive or zero, there is no bias
		// but if it is negative, we want to flip the 'end' rotation XYZW components
		const v128_t bias = wasm_v128_and(dot, wasm_f32x4_splat(-0.0F));

		// Lerp the rotation after applying the bias
		// ((1.0 - alpha) * start) + (alpha * (end ^ bias)) == (start - alpha * start) + (alpha * (end ^ bias))
		const v128_t alpha_ = wasm_f32x4_splat(alpha);
		const v128_t interpolated_rotation = wasm_f32x4_add(wasm_f32x4_sub(start, wasm_f32x4_mul(alpha_, start)), wasm_f32x4_mul(alpha_, wasm_v128_xor(end, bias)));

		// Due to the interpolation, the result might not be anywhere near normalized!
		// Make sure to normalize afterwards before using
		return interpolated_rotation;
#else
		// To ensure we take the shortest path, we apply a bias if the dot product is negative
		vector4f start_vector = quat_to_vector(start);
		vector4f end_vector = quat_to_vector(end);
		float dot = vector_dot(start_vector, end_vector);
		float bias = dot >= 0.0F ? 1.0F : -1.0F;
		// ((1.0 - alpha) * start) + (alpha * (end * bias)) == (start - alpha * start) + (alpha * (end * bias))
		vector4f interpolated_rotation = vector_mul_add(vector_mul(end_vector, bias), alpha, vector_neg_mul_sub(start_vector, alpha, start_vector));

		// Due to the interpolation, the result might not be anywhere near normalized!
		// Make sure to normalize afterwards before using
		return vector_to_quat(interpolated_rotation);
#endif
	}

	namespace acl_impl
	{
		// ///////////////////////////////////////////////////////////////////////
		// The following functions come in packed and scalar form and are specifically
		// crafted to ensure determinism between compression and decompression.
		// The packed functions have a numbered suffix dictating how many elements
		// are processed while scalar functions have the 'stable' suffix.
		// ///////////////////////////////////////////////////////////////////////

		// About 31 cycles with AVX on Skylake
		// Force inline this function, we only use it to keep the code readable
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE rtm::vector4f RTM_SIMD_CALL quat_from_positive_w_x4(rtm::vector4f_arg0 xxxx, rtm::vector4f_arg1 yyyy, rtm::vector4f_arg2 zzzz)
		{
			// 1.0 - (x * x)
			rtm::vector4f result = rtm::vector_neg_mul_sub(xxxx, xxxx, rtm::vector_set(1.0F));
			// result - (y * y)
			result = rtm::vector_neg_mul_sub(yyyy, yyyy, result);
			// result - (z * z)
			const rtm::vector4f wwww_squared = rtm::vector_neg_mul_sub(zzzz, zzzz, result);

			// w_squared can be negative either due to rounding or due to quantization imprecision, we take the absolute value
			// to ensure the resulting quaternion is always normalized with a positive W component
			return rtm::vector_sqrt(rtm::vector_abs(wwww_squared));
		}

#if defined(ACL_IMPL_USE_AVX_8_WIDE_DECOMP)
		// Force inline this function, we only use it to keep the code readable
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE __m256 RTM_SIMD_CALL quat_from_positive_w_avx8(__m256 xxxx0_xxxx1, __m256 yyyy0_yyyy1, __m256 zzzz0_zzzz1)
		{
			const __m256 one_v = _mm256_set1_ps(1.0F);

			const __m256 xxxx0_xxxx1_squared = _mm256_mul_ps(xxxx0_xxxx1, xxxx0_xxxx1);
			const __m256 yyyy0_yyyy1_squared = _mm256_mul_ps(yyyy0_yyyy1, yyyy0_yyyy1);
			const __m256 zzzz0_zzzz1_squared = _mm256_mul_ps(zzzz0_zzzz1, zzzz0_zzzz1);

			const __m256 wwww0_wwww1_squared = _mm256_sub_ps(_mm256_sub_ps(_mm256_sub_ps(one_v, xxxx0_xxxx1_squared), yyyy0_yyyy1_squared), zzzz0_zzzz1_squared);

			const __m256i abs_mask = _mm256_set1_epi32(0x7FFFFFFFULL);
			const __m256 wwww0_wwww1_squared_abs = _mm256_and_ps(wwww0_wwww1_squared, _mm256_castsi256_ps(abs_mask));

			return _mm256_sqrt_ps(wwww0_wwww1_squared_abs);
		}
#endif

		// About 28 cycles with AVX on Skylake
		// Force inline this function, we only use it to keep the code readable
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_lerp_no_normalization_x4(
			rtm::vector4f_arg0 xxxx0, rtm::vector4f_arg1 yyyy0, rtm::vector4f_arg2 zzzz0, rtm::vector4f_arg3 wwww0,
			rtm::vector4f_arg4 xxxx1, rtm::vector4f_arg5 yyyy1, rtm::vector4f_arg6 zzzz1, rtm::vector4f_arg7 wwww1,
			rtm::vector4f_argn interpolation_alpha,
			rtm::vector4f& interp_xxxx, rtm::vector4f& interp_yyyy, rtm::vector4f& interp_zzzz, rtm::vector4f& interp_wwww)
		{
			// Calculate the vector4 dot product: dot(start, end)
			const rtm::vector4f dot4 = rtm::vector_mul_add(wwww0, wwww1, rtm::vector_mul_add(zzzz0, zzzz1, rtm::vector_mul_add(yyyy0, yyyy1, rtm::vector_mul(xxxx0, xxxx1))));

			// Calculate the bias, if the dot product is positive or zero, there is no bias
			// but if it is negative, we want to flip the 'end' rotation XYZW components
			const rtm::vector4f neg_zero = rtm::vector_set(-0.0F);
			const rtm::vector4f bias = rtm::vector_and(dot4, neg_zero);

			// Apply our bias to the 'end'
			const rtm::vector4f xxxx1_with_bias = rtm::vector_xor(xxxx1, bias);
			const rtm::vector4f yyyy1_with_bias = rtm::vector_xor(yyyy1, bias);
			const rtm::vector4f zzzz1_with_bias = rtm::vector_xor(zzzz1, bias);
			const rtm::vector4f wwww1_with_bias = rtm::vector_xor(wwww1, bias);

			// Lerp the rotation after applying the bias
			// ((1.0 - alpha) * start) + (alpha * (end ^ bias)) == (start - alpha * start) + (alpha * (end ^ bias))
			interp_xxxx = rtm::vector_mul_add(xxxx1_with_bias, interpolation_alpha, rtm::vector_neg_mul_sub(xxxx0, interpolation_alpha, xxxx0));
			interp_yyyy = rtm::vector_mul_add(yyyy1_with_bias, interpolation_alpha, rtm::vector_neg_mul_sub(yyyy0, interpolation_alpha, yyyy0));
			interp_zzzz = rtm::vector_mul_add(zzzz1_with_bias, interpolation_alpha, rtm::vector_neg_mul_sub(zzzz0, interpolation_alpha, zzzz0));
			interp_wwww = rtm::vector_mul_add(wwww1_with_bias, interpolation_alpha, rtm::vector_neg_mul_sub(wwww0, interpolation_alpha, wwww0));
		}

		// About 9 cycles with AVX on Skylake
		// Force inline this function, we only use it to keep the code readable
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_normalize_x4(rtm::vector4f& xxxx, rtm::vector4f& yyyy, rtm::vector4f& zzzz, rtm::vector4f& wwww)
		{
			const rtm::vector4f dot4 = rtm::vector_mul_add(wwww, wwww, rtm::vector_mul_add(zzzz, zzzz, rtm::vector_mul_add(yyyy, yyyy, rtm::vector_mul(xxxx, xxxx))));

			const rtm::vector4f len4 = rtm::vector_sqrt(dot4);
			const rtm::vector4f inv_len4 = rtm::vector_div(rtm::vector_set(1.0F), len4);

			xxxx = rtm::vector_mul(xxxx, inv_len4);
			yyyy = rtm::vector_mul(yyyy, inv_len4);
			zzzz = rtm::vector_mul(zzzz, inv_len4);
			wwww = rtm::vector_mul(wwww, inv_len4);
		}

		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_mul_x4(
			rtm::vector4f_arg0 lhs_xxxx, rtm::vector4f_arg1 lhs_yyyy, rtm::vector4f_arg2 lhs_zzzz, rtm::vector4f_arg3 lhs_wwww,
			rtm::vector4f_arg4 rhs_xxxx, rtm::vector4f_arg5 rhs_yyyy, rtm::vector4f_arg6 rhs_zzzz, rtm::vector4f_arg7 rhs_wwww,
			rtm::vector4f& out_result_xxxx, rtm::vector4f& out_result_yyyy, rtm::vector4f& out_result_zzzz, rtm::vector4f& out_result_wwww) RTM_NO_EXCEPT
		{
			out_result_xxxx = rtm::vector_neg_mul_sub(rhs_zzzz, lhs_yyyy, rtm::vector_mul_add(rhs_yyyy, lhs_zzzz, rtm::vector_mul_add(rhs_xxxx, lhs_wwww, rtm::vector_mul(rhs_wwww, lhs_xxxx))));
			out_result_yyyy = rtm::vector_mul_add(rhs_zzzz, lhs_xxxx, rtm::vector_mul_add(rhs_yyyy, lhs_wwww, rtm::vector_neg_mul_sub(rhs_xxxx, lhs_zzzz, rtm::vector_mul(rhs_wwww, lhs_yyyy))));
			out_result_zzzz = rtm::vector_mul_add(rhs_zzzz, lhs_wwww, rtm::vector_neg_mul_sub(rhs_yyyy, lhs_xxxx, rtm::vector_mul_add(rhs_xxxx, lhs_yyyy, rtm::vector_mul(rhs_wwww, lhs_zzzz))));
			out_result_wwww = rtm::vector_neg_mul_sub(rhs_zzzz, lhs_zzzz, rtm::vector_neg_mul_sub(rhs_yyyy, lhs_yyyy, rtm::vector_neg_mul_sub(rhs_xxxx, lhs_xxxx, rtm::vector_mul(rhs_wwww, lhs_wwww))));
		}

		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_mul_vector3_x4(
			rtm::vector4f_arg0 vector_xxxx, rtm::vector4f_arg1 vector_yyyy, rtm::vector4f_arg2 vector_zzzz,
			rtm::quatf_arg3 rotation,
			rtm::vector4f& out_result_xxxx, rtm::vector4f& out_result_yyyy, rtm::vector4f& out_result_zzzz) RTM_NO_EXCEPT
		{
			// AoS equivalent
			// quatf vector_quat = quat_set_w(vector_to_quat(vector), 0.0f);
			// quatf inv_rotation = quat_conjugate(rotation);
			// return quat_to_vector(quat_mul(quat_mul(inv_rotation, vector_quat), rotation));

			rtm::quatf inv_rotation = rtm::quat_conjugate(rotation);

			rtm::vector4f inv_rotation_v = rtm::quat_to_vector(inv_rotation);
			rtm::vector4f inv_rotation_xxxx = rtm::vector_dup_x(inv_rotation_v);
			rtm::vector4f inv_rotation_yyyy = rtm::vector_dup_y(inv_rotation_v);
			rtm::vector4f inv_rotation_zzzz = rtm::vector_dup_z(inv_rotation_v);
			rtm::vector4f inv_rotation_wwww = rtm::vector_dup_w(inv_rotation_v);

			rtm::vector4f tmp_xxxx;
			rtm::vector4f tmp_yyyy;
			rtm::vector4f tmp_zzzz;
			rtm::vector4f tmp_wwww;

			// We know that vector_wwww is zero and so we can cut down a few operations
			// rtm::vector4f vector_wwww = rtm::vector_zero();
			// quat_mul_x4(
			//	 inv_rotation_xxxx, inv_rotation_yyyy, inv_rotation_zzzz, inv_rotation_wwww,
			//	 vector_xxxx, vector_yyyy, vector_zzzz, vector_wwww,
			//	 tmp_xxxx, tmp_yyyy, tmp_zzzz, tmp_wwww);
			//
			// Inlined and optimized
			// tmp_xxxx = rtm::vector_neg_mul_sub(vector_zzzz, inv_rotation_yyyy, rtm::vector_mul_add(vector_yyyy, inv_rotation_zzzz, rtm::vector_mul(vector_xxxx, inv_rotation_wwww)));
			// tmp_yyyy = rtm::vector_mul_add(vector_zzzz, inv_rotation_xxxx, rtm::vector_neg_mul_sub(vector_xxxx, inv_rotation_zzzz, rtm::vector_mul(vector_yyyy, inv_rotation_wwww)));
			// tmp_zzzz = rtm::vector_mul_add(vector_zzzz, inv_rotation_wwww, rtm::vector_neg_mul_sub(vector_yyyy, inv_rotation_xxxx, rtm::vector_mul(vector_xxxx, inv_rotation_yyyy)));
			// tmp_wwww = rtm::vector_neg_mul_sub(vector_zzzz, inv_rotation_zzzz, rtm::vector_neg_mul_sub(vector_yyyy, inv_rotation_yyyy, rtm::vector_neg(rtm::vector_mul(vector_xxxx, inv_rotation_xxxx))));
			//
			// Hand optimize because Apple clang struggles to re-order the instructions
			// to minimize dependencies. Ideally, we want independent instructions to dispatch
			// together to facilitate simultaneous execution.
			// The terms with vector_xxxx in tmp_yyyy and tmp_wwww are negative. The inverse rotation is the
			// conjugate, thus (-inv_rotation.z) == rotation.z and (-inv_rotation.x) == rotation.x.
			rtm::vector4f rotation_v = rtm::quat_to_vector(rotation);
			rtm::vector4f rotation_xxxx = rtm::vector_dup_x(rotation_v);
			rtm::vector4f rotation_yyyy = rtm::vector_dup_y(rotation_v);
			rtm::vector4f rotation_zzzz = rtm::vector_dup_z(rotation_v);
			rtm::vector4f rotation_wwww = rtm::vector_dup_w(rotation_v);

			tmp_xxxx = rtm::vector_mul(vector_xxxx, inv_rotation_wwww);
			tmp_yyyy = rtm::vector_mul(vector_xxxx, rotation_zzzz);
			tmp_zzzz = rtm::vector_mul(vector_xxxx, inv_rotation_yyyy);
			tmp_wwww = rtm::vector_mul(vector_xxxx, rotation_xxxx);

			tmp_xxxx = rtm::vector_mul_add(vector_yyyy, inv_rotation_zzzz, tmp_xxxx);
			tmp_yyyy = rtm::vector_mul_add(vector_yyyy, inv_rotation_wwww, tmp_yyyy);
			tmp_zzzz = rtm::vector_neg_mul_sub(vector_yyyy, inv_rotation_xxxx, tmp_zzzz);
			tmp_wwww = rtm::vector_neg_mul_sub(vector_yyyy, inv_rotation_yyyy, tmp_wwww);

			tmp_xxxx = rtm::vector_neg_mul_sub(vector_zzzz, inv_rotation_yyyy, tmp_xxxx);
			tmp_yyyy = rtm::vector_mul_add(vector_zzzz, inv_rotation_xxxx, tmp_yyyy);
			tmp_zzzz = rtm::vector_mul_add(vector_zzzz, inv_rotation_wwww, tmp_zzzz);
			tmp_wwww = rtm::vector_neg_mul_sub(vector_zzzz, inv_rotation_zzzz, tmp_wwww);

			// We know that result_wwww is discarded and so we can cut down a few operations
			// quat_mul_x4(
			//	 tmp_xxxx, tmp_yyyy, tmp_zzzz, tmp_wwww,
			//	 rotation_xxxx, rotation_yyyy, rotation_zzzz, rotation_wwww,
			//	 out_result_xxxx, out_result_yyyy, out_result_zzzz, tmp_wwww);
			//
			// Inlined and optimized
			// out_result_xxxx = rtm::vector_neg_mul_sub(rotation_zzzz, tmp_yyyy, rtm::vector_mul_add(rotation_yyyy, tmp_zzzz, rtm::vector_mul_add(rotation_xxxx, tmp_wwww, rtm::vector_mul(rotation_wwww, tmp_xxxx))));
			// out_result_yyyy = rtm::vector_mul_add(rotation_zzzz, tmp_xxxx, rtm::vector_mul_add(rotation_yyyy, tmp_wwww, rtm::vector_neg_mul_sub(rotation_xxxx, tmp_zzzz, rtm::vector_mul(rotation_wwww, tmp_yyyy))));
			// out_result_zzzz = rtm::vector_mul_add(rotation_zzzz, tmp_wwww, rtm::vector_neg_mul_sub(rotation_yyyy, tmp_xxxx, rtm::vector_mul_add(rotation_xxxx, tmp_yyyy, rtm::vector_mul(rotation_wwww, tmp_zzzz))));
			//
			// Hand optimize because Apple clang struggles to re-order the instructions
			// to minimize dependencies. Ideally, we want independent instructions to dispatch
			// together to facilitate simultaneous execution.
			rtm::vector4f result_xxxx = rtm::vector_mul(rotation_wwww, tmp_xxxx);
			rtm::vector4f result_yyyy = rtm::vector_mul(rotation_wwww, tmp_yyyy);
			rtm::vector4f result_zzzz = rtm::vector_mul(rotation_wwww, tmp_zzzz);

			result_xxxx = rtm::vector_mul_add(rotation_xxxx, tmp_wwww, result_xxxx);
			result_yyyy = rtm::vector_neg_mul_sub(rotation_xxxx, tmp_zzzz, result_yyyy);
			result_zzzz = rtm::vector_mul_add(rotation_xxxx, tmp_yyyy, result_zzzz);

			result_xxxx = rtm::vector_mul_add(rotation_yyyy, tmp_zzzz, result_xxxx);
			result_yyyy = rtm::vector_mul_add(rotation_yyyy, tmp_wwww, result_yyyy);
			result_zzzz = rtm::vector_neg_mul_sub(rotation_yyyy, tmp_xxxx, result_zzzz);

			out_result_xxxx = rtm::vector_neg_mul_sub(rotation_zzzz, tmp_yyyy, result_xxxx);
			out_result_yyyy = rtm::vector_mul_add(rotation_zzzz, tmp_xxxx, result_yyyy);
			out_result_zzzz = rtm::vector_mul_add(rotation_zzzz, tmp_wwww, result_zzzz);
		}

		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE rtm::scalarf RTM_SIMD_CALL vector_dot_stable(rtm::vector4f_arg0 input0, rtm::vector4f_arg1 input1) RTM_NO_EXCEPT
		{
			// SIMD NEON uses fused multiply-accumulate, we need to make sure to use it with the scalar version as well
#if defined(RTM_NEON_INTRINSICS)
			const rtm::scalarf x0 = rtm::vector_get_x_as_scalar(input0);
			const rtm::scalarf y0 = rtm::vector_get_y_as_scalar(input0);
			const rtm::scalarf z0 = rtm::vector_get_z_as_scalar(input0);
			const rtm::scalarf w0 = rtm::vector_get_w_as_scalar(input0);

			const rtm::scalarf x1 = rtm::vector_get_x_as_scalar(input1);
			const rtm::scalarf y1 = rtm::vector_get_y_as_scalar(input1);
			const rtm::scalarf z1 = rtm::vector_get_z_as_scalar(input1);
			const rtm::scalarf w1 = rtm::vector_get_w_as_scalar(input1);

			const rtm::scalarf dot = rtm::scalar_mul_add(w0, w1, rtm::scalar_mul_add(z0, z1, rtm::scalar_mul_add(y0, y1, rtm::scalar_mul(x0, x1))));
#else
			const rtm::vector4f input0_mul_input1 = rtm::vector_mul(input0, input1);

			rtm::scalarf dot = rtm::vector_get_x_as_scalar(input0_mul_input1);
			dot = rtm::scalar_add(dot, rtm::vector_get_y_as_scalar(input0_mul_input1));
			dot = rtm::scalar_add(dot, rtm::vector_get_z_as_scalar(input0_mul_input1));
			dot = rtm::scalar_add(dot, rtm::vector_get_w_as_scalar(input0_mul_input1));
#endif

			return dot;
		}

		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE rtm::quatf RTM_SIMD_CALL quat_from_positive_w_stable(rtm::vector4f_arg0 input) RTM_NO_EXCEPT
		{
			const rtm::scalarf x = rtm::vector_get_x_as_scalar(input);
			const rtm::scalarf y = rtm::vector_get_y_as_scalar(input);
			const rtm::scalarf z = rtm::vector_get_z_as_scalar(input);

			// 1.0 - (x * x)
			rtm::scalarf result = rtm::scalar_neg_mul_sub(x, x, rtm::scalar_set(1.0F));
			// result - (y * y)
			result = rtm::scalar_neg_mul_sub(y, y, result);
			// result - (z * z)
			const rtm::scalarf w_squared = rtm::scalar_neg_mul_sub(z, z, result);

			// w_squared can be negative either due to rounding or due to quantization imprecision, we take the absolute value
			// to ensure the resulting quaternion is always normalized with a positive W component
			const rtm::scalarf w = rtm::scalar_sqrt(rtm::scalar_abs(w_squared));
			return rtm::quat_set_w(rtm::vector_to_quat(input), w);
		}

		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE rtm::quatf RTM_SIMD_CALL quat_normalize_stable(rtm::quatf_arg0 input) RTM_NO_EXCEPT
		{
			rtm::vector4f input_v = rtm::quat_to_vector(input);

			rtm::scalarf dot = vector_dot_stable(input_v, input_v);

			rtm::scalarf inv_len = rtm::scalar_div(rtm::scalar_set(1.0F),  rtm::scalar_sqrt(dot));
			return rtm::vector_to_quat(rtm::vector_mul(input_v, inv_len));
		}

		RTM_DISABLE_SECURITY_COOKIE_CHECK inline rtm::quatf RTM_SIMD_CALL quat_lerp_stable(rtm::quatf_arg0 start, rtm::quatf_arg1 end, float alpha) RTM_NO_EXCEPT
		{
			rtm::vector4f start_v = rtm::quat_to_vector(start);
			rtm::vector4f end_v = rtm::quat_to_vector(end);

			rtm::scalarf dot = vector_dot_stable(start_v, end_v);

			rtm::scalarf bias = rtm::scalar_set(rtm::scalar_cast(dot) >= 0.0F ? 1.0F : -1.0F);

			// ((1.0 - alpha) * start) + (alpha * (end * bias)) == (start - alpha * start) + (alpha * (end * bias))
			rtm::vector4f interpolated_rotation = rtm::vector_mul_add(rtm::vector_mul(end_v, bias), alpha, rtm::vector_neg_mul_sub(start_v, alpha, start_v));

			return quat_normalize_stable(rtm::vector_to_quat(interpolated_rotation));
		}

		// ///////////////////////////////////////////////////////////////////////
		// The rotation formats that drop one component (quatf_drop_largest_full and quatf_drop_largest_variable).
		// A packed rotation holds the three kept components in [x, y, z], in their order, and the dropped
		// component in [w]: (kept0, kept1, kept2, dropped). The dropped component is positive or zero.
		// The compressed data stores the index of the dropped component on 2 bits: [w, x, y, z] = [0, 1, 2, 3].
		// W has the value 0: a rotation that drops W has the same bits as with a format that always drops W.
		// The functions below use the index in [x, y, z, w] = [0, 1, 2, 3].
		// ///////////////////////////////////////////////////////////////////////

		// The bit of a float32 that holds the index of the dropped component in a full precision sample.
		// Each component is in [-1.0, 1.0], thus its exponent is 127 or less and this bit is always 0.
		// [x] holds the low bit of the index and [y] holds the high bit.
		constexpr uint32_t k_dropped_component_float_bit = 0x40000000U;

		// Returns the bits of a float32
		inline uint32_t float_to_bits(float value)
		{
			uint32_t bits;
			std::memcpy(&bits, &value, sizeof(uint32_t));
			return bits;
		}

		// Returns the float32 that has these bits
		inline float bits_to_float(uint32_t bits)
		{
			float value;
			std::memcpy(&value, &bits, sizeof(float));
			return value;
		}

		// Returns the 2 bits that the compressed data stores for the index of a dropped component
		constexpr uint32_t encode_dropped_component(uint32_t component) { return (component + 1) & 3; }

		// Returns the index of a dropped component from the 2 bits that the compressed data stores
		constexpr uint32_t decode_dropped_component(uint32_t encoded_component) { return (encoded_component + 3) & 3; }

		// Returns the index of the component with the largest absolute value, W wins a tie
		inline uint32_t RTM_SIMD_CALL quat_get_largest_component(rtm::quatf_arg0 rotation)
		{
			float components[4];
			rtm::quat_store(rotation, &components[0]);

			// Keep the largest value in a variable: an array read with a variable index forces the array to the stack
			uint32_t largest_component = 3;
			float largest_value = rtm::scalar_abs(components[3]);
			for (uint32_t component = 0; component < 3; ++component)
			{
				const float value = rtm::scalar_abs(components[component]);
				if (value > largest_value)
				{
					largest_component = component;
					largest_value = value;
				}
			}

			return largest_component;
		}

		// Returns (kept0, kept1, kept2, dropped) with the dropped component positive or zero
		inline rtm::vector4f RTM_SIMD_CALL quat_drop_component(rtm::quatf_arg0 rotation, uint32_t component)
		{
			ACL_ASSERT(component < 4, "Invalid component index");

			const rtm::vector4f value = rtm::quat_to_vector(rotation);

			rtm::vector4f packed;
			switch (component)
			{
			case 0:		packed = rtm::vector_mix<rtm::mix4::y, rtm::mix4::z, rtm::mix4::w, rtm::mix4::x>(value, value); break;
			case 1:		packed = rtm::vector_mix<rtm::mix4::x, rtm::mix4::z, rtm::mix4::w, rtm::mix4::y>(value, value); break;
			case 2:		packed = rtm::vector_mix<rtm::mix4::x, rtm::mix4::y, rtm::mix4::w, rtm::mix4::z>(value, value); break;
			default:	packed = value; break;
			}

			// q and -q are the same rotation: flip each sign bit with the sign bit of the dropped component
			const rtm::vector4f dropped_sign = rtm::vector_and(rtm::vector_dup_w(packed), rtm::vector_set(-0.0F));
			return rtm::vector_xor(packed, dropped_sign);
		}

		// Moves the components of (kept0, kept1, kept2, dropped) back into [x, y, z, w], the inverse of quat_drop_component
		inline rtm::quatf RTM_SIMD_CALL quat_restore_dropped_component(rtm::quatf_arg0 rotation, uint32_t component)
		{
			ACL_ASSERT(component < 4, "Invalid component index");

#if defined(RTM_NEON64_INTRINSICS)
			// Table lookup moves the dropped component without a branch
			alignas(64) static constexpr uint8_t k_restore_shuffle[4][16] =
			{
				{ 12, 13, 14, 15,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11 }, // drop x -> [w, x, y, z]
				{  0,  1,  2,  3, 12, 13, 14, 15,  4,  5,  6,  7,  8,  9, 10, 11 }, // drop y -> [x, w, y, z]
				{  0,  1,  2,  3,  4,  5,  6,  7, 12, 13, 14, 15,  8,  9, 10, 11 }, // drop z -> [x, y, w, z]
				{  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 }, // drop w -> [x, y, z, w]
			};
			const uint8x16_t mask = vld1q_u8(k_restore_shuffle[component]);
			return vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(rotation), mask));
#else
			// A shuffle moves each component, see quat_drop_component
			// Note: GCC 14 has an internal compiler error when it inlines a version that reads each lane and sets it again
			const rtm::vector4f value = rtm::quat_to_vector(rotation);

			switch (component)
			{
			case 0:		return rtm::vector_to_quat(rtm::vector_mix<rtm::mix4::w, rtm::mix4::x, rtm::mix4::y, rtm::mix4::z>(value, value));
			case 1:		return rtm::vector_to_quat(rtm::vector_mix<rtm::mix4::x, rtm::mix4::w, rtm::mix4::y, rtm::mix4::z>(value, value));
			case 2:		return rtm::vector_to_quat(rtm::vector_mix<rtm::mix4::x, rtm::mix4::y, rtm::mix4::w, rtm::mix4::z>(value, value));
			default:	return rotation;
			}
#endif
		}

		// Moves the components of 4 rotations (kept0, kept1, kept2, dropped) back into [x, y, z, w]
		// Each mask tells which lanes drop [x], [y], or [z], the other lanes drop [w]
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_restore_dropped_component_x4(
			rtm::vector4f& xxxx, rtm::vector4f& yyyy, rtm::vector4f& zzzz, rtm::vector4f& wwww,
			rtm::mask4f_arg0 drops_x, rtm::mask4f_arg1 drops_y, rtm::mask4f_arg2 drops_z)
		{
			const rtm::mask4f drops_x_or_y = rtm::mask_or(drops_x, drops_y);
			const rtm::mask4f drops_x_or_y_or_z = rtm::mask_or(drops_x_or_y, drops_z);

			const rtm::vector4f kept0 = xxxx;
			const rtm::vector4f kept1 = yyyy;
			const rtm::vector4f kept2 = zzzz;
			const rtm::vector4f dropped = wwww;

			xxxx = rtm::vector_select(drops_x, dropped, kept0);
			yyyy = rtm::vector_select(drops_x, kept0, rtm::vector_select(drops_y, dropped, kept1));
			zzzz = rtm::vector_select(drops_x_or_y, kept1, rtm::vector_select(drops_z, dropped, kept2));
			wwww = rtm::vector_select(drops_x_or_y_or_z, kept2, dropped);
		}

		// Returns the masks of the lanes that drop [x], [y], or [z] from 4 bytes of per sub-track metadata
		// Bits [5, 6] of each byte hold the encoded index of the dropped component
		// The SIMD paths keep the index in place: they AND with the index bits and compare with the shifted
		// encoded values, which removes a shift
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL get_dropped_component_masks_x4(
			const uint8_t* format_per_track_data,
			rtm::mask4f& out_drops_x, rtm::mask4f& out_drops_y, rtm::mask4f& out_drops_z)
		{
			constexpr uint32_t component_mask = 3U << 5;
			constexpr uint32_t drops_x_value = encode_dropped_component(0) << 5;
			constexpr uint32_t drops_y_value = encode_dropped_component(1) << 5;
			constexpr uint32_t drops_z_value = encode_dropped_component(2) << 5;

#if defined(RTM_SSE2_INTRINSICS)
			const int32_t packed_bytes = unaligned_load<int32_t>(format_per_track_data);

			const __m128i zero = _mm_setzero_si128();
			const __m128i bytes_u8 = _mm_cvtsi32_si128(packed_bytes);
			const __m128i bytes_u32 = _mm_unpacklo_epi16(_mm_unpacklo_epi8(bytes_u8, zero), zero);
			const __m128i shifted_components = _mm_and_si128(bytes_u32, _mm_set1_epi32(static_cast<int32_t>(component_mask)));

			out_drops_x = _mm_castsi128_ps(_mm_cmpeq_epi32(shifted_components, _mm_set1_epi32(static_cast<int32_t>(drops_x_value))));
			out_drops_y = _mm_castsi128_ps(_mm_cmpeq_epi32(shifted_components, _mm_set1_epi32(static_cast<int32_t>(drops_y_value))));
			out_drops_z = _mm_castsi128_ps(_mm_cmpeq_epi32(shifted_components, _mm_set1_epi32(static_cast<int32_t>(drops_z_value))));
#elif defined(RTM_NEON_INTRINSICS)
			const uint32_t packed_bytes = unaligned_load<uint32_t>(format_per_track_data);

			const uint8x8_t bytes_u8 = vreinterpret_u8_u32(vdup_n_u32(packed_bytes));
			const uint32x4_t bytes_u32 = vmovl_u16(vget_low_u16(vmovl_u8(bytes_u8)));
			const uint32x4_t shifted_components = vandq_u32(bytes_u32, vdupq_n_u32(component_mask));

			out_drops_x = vceqq_u32(shifted_components, vdupq_n_u32(drops_x_value));
			out_drops_y = vceqq_u32(shifted_components, vdupq_n_u32(drops_y_value));
			out_drops_z = vceqq_u32(shifted_components, vdupq_n_u32(drops_z_value));
#elif defined(RTM_WASM128_INTRINSICS)
			const v128_t bytes_u8 = wasm_v128_load32_zero(format_per_track_data);
			const v128_t bytes_u32 = wasm_u32x4_extend_low_u16x8(wasm_u16x8_extend_low_u8x16(bytes_u8));
			const v128_t shifted_components = wasm_v128_and(bytes_u32, wasm_i32x4_splat(static_cast<int32_t>(component_mask)));

			out_drops_x = wasm_i32x4_eq(shifted_components, wasm_i32x4_splat(static_cast<int32_t>(drops_x_value)));
			out_drops_y = wasm_i32x4_eq(shifted_components, wasm_i32x4_splat(static_cast<int32_t>(drops_y_value)));
			out_drops_z = wasm_i32x4_eq(shifted_components, wasm_i32x4_splat(static_cast<int32_t>(drops_z_value)));
#else
			const rtm::vector4f shifted_components = rtm::vector_set(
				float(format_per_track_data[0] & component_mask), float(format_per_track_data[1] & component_mask),
				float(format_per_track_data[2] & component_mask), float(format_per_track_data[3] & component_mask));

			out_drops_x = rtm::vector_equal(shifted_components, rtm::vector_set(float(drops_x_value)));
			out_drops_y = rtm::vector_equal(shifted_components, rtm::vector_set(float(drops_y_value)));
			out_drops_z = rtm::vector_equal(shifted_components, rtm::vector_set(float(drops_z_value)));
#endif
		}

		// Stores the index of the dropped component in bit 30 of [x] and [y] of a packed full precision rotation
		inline rtm::vector4f RTM_SIMD_CALL encode_dropped_component_in_floats(rtm::vector4f_arg0 packed_rotation, uint32_t component)
		{
			const uint32_t encoded_component = encode_dropped_component(component);

			uint32_t x = float_to_bits(float(rtm::vector_get_x(packed_rotation)));
			uint32_t y = float_to_bits(float(rtm::vector_get_y(packed_rotation)));
			ACL_ASSERT((x & k_dropped_component_float_bit) == 0 && (y & k_dropped_component_float_bit) == 0, "Expected a component in [-1.0, 1.0]");

			x |= (encoded_component & 1) != 0 ? k_dropped_component_float_bit : 0;
			y |= (encoded_component & 2) != 0 ? k_dropped_component_float_bit : 0;

			return rtm::vector_set(bits_to_float(x), bits_to_float(y), float(rtm::vector_get_z(packed_rotation)), float(rtm::vector_get_w(packed_rotation)));
		}

		// Clears bit 30 of [x] and [y] of a packed full precision rotation and returns the index of the dropped component
		inline rtm::vector4f RTM_SIMD_CALL decode_dropped_component_from_floats(rtm::vector4f_arg0 packed_rotation, uint32_t& out_component)
		{
			uint32_t x = float_to_bits(float(rtm::vector_get_x(packed_rotation)));
			uint32_t y = float_to_bits(float(rtm::vector_get_y(packed_rotation)));

			const uint32_t encoded_component = ((x & k_dropped_component_float_bit) != 0 ? 1U : 0U) | ((y & k_dropped_component_float_bit) != 0 ? 2U : 0U);
			out_component = decode_dropped_component(encoded_component);

			x &= ~k_dropped_component_float_bit;
			y &= ~k_dropped_component_float_bit;

			return rtm::vector_set(bits_to_float(x), bits_to_float(y), float(rtm::vector_get_z(packed_rotation)), float(rtm::vector_get_w(packed_rotation)));
		}

		// Clears bit 30 of [x] and [y] of 4 packed full precision rotations and returns the masks of the lanes
		// that drop [x], [y], or [z]
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL decode_dropped_component_from_floats_x4(
			rtm::vector4f& xxxx, rtm::vector4f& yyyy,
			rtm::mask4f& out_drops_x, rtm::mask4f& out_drops_y, rtm::mask4f& out_drops_z)
		{
#if defined(RTM_NEON_INTRINSICS)
			const uint32x4_t bit = vdupq_n_u32(k_dropped_component_float_bit);
			const uint32x4_t xxxx_u32 = vreinterpretq_u32_f32(xxxx);
			const uint32x4_t yyyy_u32 = vreinterpretq_u32_f32(yyyy);

			const uint32x4_t low_bit = vtstq_u32(xxxx_u32, bit);
			const uint32x4_t high_bit = vtstq_u32(yyyy_u32, bit);

			// [w, x, y, z] = [0, 1, 2, 3]
			out_drops_x = vbicq_u32(low_bit, high_bit);
			out_drops_y = vbicq_u32(high_bit, low_bit);
			out_drops_z = vandq_u32(low_bit, high_bit);

			xxxx = vreinterpretq_f32_u32(vbicq_u32(xxxx_u32, bit));
			yyyy = vreinterpretq_f32_u32(vbicq_u32(yyyy_u32, bit));
#else
			const rtm::vector4f bit = rtm::vector_set(bits_to_float(k_dropped_component_float_bit));
			const rtm::vector4f clear_bit = rtm::vector_set(bits_to_float(~k_dropped_component_float_bit));
			const rtm::vector4f zero = rtm::vector_zero();

			// The bit alone is the float 2.0, without it the value is 0.0
			const rtm::mask4f low_bit = rtm::vector_not_equal(rtm::vector_and(xxxx, bit), zero);
			const rtm::mask4f high_bit = rtm::vector_not_equal(rtm::vector_and(yyyy, bit), zero);

			// [w, x, y, z] = [0, 1, 2, 3]
			out_drops_x = rtm::mask_and(low_bit, rtm::mask_not(high_bit));
			out_drops_y = rtm::mask_and(rtm::mask_not(low_bit), high_bit);
			out_drops_z = rtm::mask_and(low_bit, high_bit);

			xxxx = rtm::vector_and(xxxx, clear_bit);
			yyyy = rtm::vector_and(yyyy, clear_bit);
#endif
		}

#if defined(RTM_AVX_INTRINSICS)
		// Clears bit 30 of [x] and [y] of 8 packed full precision rotations and returns the masks of the lanes
		// that drop [x], [y], or [z], see 'decode_dropped_component_from_floats_x4'
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL decode_dropped_component_from_floats_avx8(
			__m256& xxxx, __m256& yyyy,
			__m256& out_drops_x, __m256& out_drops_y, __m256& out_drops_z)
		{
			const __m256 bit = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int32_t>(k_dropped_component_float_bit)));
			const __m256 zero = _mm256_setzero_ps();

			// The bit alone is the float 2.0, without it the value is 0.0
			const __m256 low_bit = _mm256_cmp_ps(_mm256_and_ps(xxxx, bit), zero, _CMP_NEQ_OQ);
			const __m256 high_bit = _mm256_cmp_ps(_mm256_and_ps(yyyy, bit), zero, _CMP_NEQ_OQ);

			// [w, x, y, z] = [0, 1, 2, 3]
			out_drops_x = _mm256_andnot_ps(high_bit, low_bit);
			out_drops_y = _mm256_andnot_ps(low_bit, high_bit);
			out_drops_z = _mm256_and_ps(low_bit, high_bit);

			xxxx = _mm256_andnot_ps(bit, xxxx);
			yyyy = _mm256_andnot_ps(bit, yyyy);
		}

		// Moves the components of 8 rotations (kept0, kept1, kept2, dropped) back into [x, y, z, w], see 'quat_restore_dropped_component_x4'
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_restore_dropped_component_avx8(
			__m256& xxxx, __m256& yyyy, __m256& zzzz, __m256& wwww,
			__m256 drops_x, __m256 drops_y, __m256 drops_z)
		{
			const __m256 drops_x_or_y = _mm256_or_ps(drops_x, drops_y);
			const __m256 drops_x_or_y_or_z = _mm256_or_ps(drops_x_or_y, drops_z);

			const __m256 kept0 = xxxx;
			const __m256 kept1 = yyyy;
			const __m256 kept2 = zzzz;
			const __m256 dropped = wwww;

			// _mm256_blendv_ps(a, b, mask) selects b where the mask is set
			xxxx = _mm256_blendv_ps(kept0, dropped, drops_x);
			yyyy = _mm256_blendv_ps(_mm256_blendv_ps(kept1, dropped, drops_y), kept0, drops_x);
			zzzz = _mm256_blendv_ps(_mm256_blendv_ps(kept2, dropped, drops_z), kept1, drops_x_or_y);
			wwww = _mm256_blendv_ps(dropped, kept2, drops_x_or_y_or_z);
		}
#endif

		// ///////////////////////////////////////////////////////////////////////
		// Modified Rodrigues Parameters (MRP): stereographic projection of a unit quaternion.
		// Encode: p = v / (1 + w)
		// Decode: s = 2 / (1 + |p|^2), v = p * s, w = s - 1
		// Smooth across 180 deg (w = 0 corresponds to |p| = 1) and preserves the sign of w
		// (|p| < 1 => w > 0, |p| > 1 => w < 0). Singularity is at 360 deg (w = -1).
		// ///////////////////////////////////////////////////////////////////////

		// Converts a unit quaternion to MRP [px, py, pz, 0] preserving its sign (caller ensures 1 + w > 0)
		inline rtm::vector4f RTM_SIMD_CALL quat_to_mrp(rtm::quatf_arg0 rotation) RTM_NO_EXCEPT
		{
			const rtm::vector4f q = rtm::quat_to_vector(rotation);
			const rtm::scalarf one_plus_w = rtm::scalar_add(rtm::scalar_set(1.0F), rtm::vector_get_w_as_scalar(q));
			const rtm::scalarf inv_denom = rtm::scalar_div(rtm::scalar_set(1.0F), one_plus_w);
			return rtm::vector_set_w(rtm::vector_mul(q, inv_denom), 0.0F);
		}

		// Converts a unit quaternion to canonical MRP [px, py, pz, 0] with w >= 0 (|p| <= 1)
		inline rtm::vector4f RTM_SIMD_CALL quat_to_mrp_positive_w(rtm::quatf_arg0 rotation) RTM_NO_EXCEPT
		{
			const rtm::vector4f q = rtm::quat_to_vector(rotation);
			const rtm::vector4f w_sign = rtm::vector_and(rtm::vector_dup_w(q), rtm::vector_set(-0.0F));
			return quat_to_mrp(rtm::vector_to_quat(rtm::vector_xor(q, w_sign)));
		}

		// Reconstructs a unit quaternion from MRP [px, py, pz] (scalar/stable, matches quat_from_mrp_x4)
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE rtm::quatf RTM_SIMD_CALL quat_from_mrp_stable(rtm::vector4f_arg0 mrp) RTM_NO_EXCEPT
		{
			const rtm::scalarf px = rtm::vector_get_x_as_scalar(mrp);
			const rtm::scalarf py = rtm::vector_get_y_as_scalar(mrp);
			const rtm::scalarf pz = rtm::vector_get_z_as_scalar(mrp);

			const rtm::scalarf one = rtm::scalar_set(1.0F);
			const rtm::scalarf two = rtm::scalar_set(2.0F);

			const rtm::scalarf denom = rtm::scalar_mul_add(pz, pz, rtm::scalar_mul_add(py, py, rtm::scalar_mul_add(px, px, one)));
			const rtm::scalarf s = rtm::scalar_div(two, denom);

			const rtm::vector4f xyz = rtm::vector_mul(mrp, s);
			const rtm::scalarf w = rtm::scalar_sub(s, one);
			return rtm::quat_set_w(rtm::vector_to_quat(xyz), w);
		}

		// Reconstructs 4 unit quaternions in SOA form from MRP [px, py, pz]
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_from_mrp_x4(
			rtm::vector4f& xxxx, rtm::vector4f& yyyy, rtm::vector4f& zzzz, rtm::vector4f& wwww) RTM_NO_EXCEPT
		{
			const rtm::vector4f one = rtm::vector_set(1.0F);
			const rtm::vector4f two = rtm::vector_set(2.0F);

			const rtm::vector4f denom = rtm::vector_mul_add(zzzz, zzzz, rtm::vector_mul_add(yyyy, yyyy, rtm::vector_mul_add(xxxx, xxxx, one)));
			const rtm::vector4f s = rtm::vector_div(two, denom);

			xxxx = rtm::vector_mul(xxxx, s);
			yyyy = rtm::vector_mul(yyyy, s);
			zzzz = rtm::vector_mul(zzzz, s);
			wwww = rtm::vector_sub(s, one);
		}

		// Computes an unnormalized quaternion collinear with exact shortest-path quaternion NLERP(q0, q1, alpha)
		// directly from two MRP vectors [px, py, pz] without per-keyframe divisions or square roots.
		// Since q = (2p, 1 - |p|^2) / (1 + |p|^2), cross-multiplying by d0*d1 = (1 + |p0|^2)(1 + |p1|^2) > 0
		// preserves exact quaternion NLERP direction; the caller normalizes the result.
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_lerp_from_mrp_no_normalization_x4(
			rtm::vector4f_arg0 p0_xxxx, rtm::vector4f_arg1 p0_yyyy, rtm::vector4f_arg2 p0_zzzz,
			rtm::vector4f_arg3 p1_xxxx, rtm::vector4f_arg4 p1_yyyy, rtm::vector4f_arg5 p1_zzzz,
			rtm::vector4f_arg6 alpha,
			rtm::vector4f& out_xxxx, rtm::vector4f& out_yyyy, rtm::vector4f& out_zzzz, rtm::vector4f& out_wwww) RTM_NO_EXCEPT
		{
			const rtm::vector4f one = rtm::vector_set(1.0F);
			const rtm::vector4f p0_sq = rtm::vector_mul_add(p0_zzzz, p0_zzzz, rtm::vector_mul_add(p0_yyyy, p0_yyyy, rtm::vector_mul(p0_xxxx, p0_xxxx)));
			const rtm::vector4f p1_sq = rtm::vector_mul_add(p1_zzzz, p1_zzzz, rtm::vector_mul_add(p1_yyyy, p1_yyyy, rtm::vector_mul(p1_xxxx, p1_xxxx)));

			const rtm::vector4f d0 = rtm::vector_add(one, p0_sq);
			const rtm::vector4f d1 = rtm::vector_add(one, p1_sq);
			const rtm::vector4f w0 = rtm::vector_sub(one, p0_sq);
			const rtm::vector4f w1 = rtm::vector_sub(one, p1_sq);

			// sign(dot(q0, q1)) == sign(4 * dot(p0, p1) + w0 * w1) since d0 * d1 > 0
			const rtm::vector4f p_dot = rtm::vector_mul_add(p0_zzzz, p1_zzzz, rtm::vector_mul_add(p0_yyyy, p1_yyyy, rtm::vector_mul(p0_xxxx, p1_xxxx)));
			const rtm::vector4f q_dot = rtm::vector_mul_add(rtm::vector_set(4.0F), p_dot, rtm::vector_mul(w0, w1));

			const rtm::vector4f dot_sign = rtm::vector_and(q_dot, rtm::vector_set(-0.0F));

			const rtm::vector4f a0 = rtm::vector_mul(rtm::vector_sub(one, alpha), d1);
			const rtm::vector4f a1 = rtm::vector_xor(rtm::vector_mul(alpha, d0), dot_sign);

			const rtm::vector4f a0_2 = rtm::vector_add(a0, a0);
			const rtm::vector4f a1_2 = rtm::vector_add(a1, a1);

			out_xxxx = rtm::vector_mul_add(a1_2, p1_xxxx, rtm::vector_mul(a0_2, p0_xxxx));
			out_yyyy = rtm::vector_mul_add(a1_2, p1_yyyy, rtm::vector_mul(a0_2, p0_yyyy));
			out_zzzz = rtm::vector_mul_add(a1_2, p1_zzzz, rtm::vector_mul(a0_2, p0_zzzz));
			out_wwww = rtm::vector_mul_add(a1, w1, rtm::vector_mul(a0, w0));
		}

		// Scalar/single-track exact shortest-path quaternion NLERP directly from two MRP vectors (0 per-keyframe divs)
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE rtm::quatf RTM_SIMD_CALL quat_lerp_from_mrp_stable(
			rtm::vector4f_arg0 p0, rtm::vector4f_arg1 p1, float alpha) RTM_NO_EXCEPT
		{
			const rtm::scalarf p0_sq = rtm::vector_length_squared3_as_scalar(p0);
			const rtm::scalarf p1_sq = rtm::vector_length_squared3_as_scalar(p1);
			const rtm::scalarf one = rtm::scalar_set(1.0F);

			const rtm::scalarf d0 = rtm::scalar_add(one, p0_sq);
			const rtm::scalarf d1 = rtm::scalar_add(one, p1_sq);
			const rtm::scalarf w0 = rtm::scalar_sub(one, p0_sq);
			const rtm::scalarf w1 = rtm::scalar_sub(one, p1_sq);

			const rtm::scalarf p_dot = rtm::vector_dot3_as_scalar(p0, p1);
			const rtm::scalarf q_dot = rtm::scalar_mul_add(rtm::scalar_set(4.0F), p_dot, rtm::scalar_mul(w0, w1));

			const float a0 = (1.0F - alpha) * float(d1);
			const float a1_raw = alpha * float(d0);
			const float a1 = float(q_dot) < 0.0F ? -a1_raw : a1_raw;

			const rtm::vector4f xyz = rtm::vector_mul_add(p1, 2.0F * a1, rtm::vector_mul(p0, 2.0F * a0));
			const float w = a0 * float(w0) + a1 * float(w1);
			return quat_normalize_stable(rtm::quat_set_w(rtm::vector_to_quat(xyz), w));
		}

#if defined(RTM_AVX_INTRINSICS)
		// Reconstructs 8 unit quaternions in SOA form from MRP [px, py, pz]
		RTM_DISABLE_SECURITY_COOKIE_CHECK RTM_FORCE_INLINE void RTM_SIMD_CALL quat_from_mrp_avx8(
			__m256& xxxx0_xxxx1, __m256& yyyy0_yyyy1, __m256& zzzz0_zzzz1, __m256& wwww0_wwww1) RTM_NO_EXCEPT
		{
			const __m256 one_v = _mm256_set1_ps(1.0F);
			const __m256 two_v = _mm256_set1_ps(2.0F);

			const __m256 p2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(xxxx0_xxxx1, xxxx0_xxxx1), _mm256_mul_ps(yyyy0_yyyy1, yyyy0_yyyy1)), _mm256_mul_ps(zzzz0_zzzz1, zzzz0_zzzz1));
			const __m256 s = _mm256_div_ps(two_v, _mm256_add_ps(one_v, p2));

			xxxx0_xxxx1 = _mm256_mul_ps(xxxx0_xxxx1, s);
			yyyy0_yyyy1 = _mm256_mul_ps(yyyy0_yyyy1, s);
			zzzz0_zzzz1 = _mm256_mul_ps(zzzz0_zzzz1, s);
			wwww0_wwww1 = _mm256_sub_ps(s, one_v);
		}
#endif
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
