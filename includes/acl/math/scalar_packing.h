#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2017 Nicholas Frechette & Animation Compression Library contributors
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
/// The functions that quantize and pack scalar values.

#include "acl/version.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/error.h"
#include "acl/core/memory_utils.h"

#include <rtm/scalarf.h>

#include <cstdint>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	/// Quantizes a value in the range [0.0, 1.0] to an unsigned integer with the given number of bits.
	/// The number of bits must be less than 31.
	ACL_NO_DISCARD inline uint32_t pack_scalar_unsigned(float input, uint32_t num_bits)
	{
		ACL_ASSERT(num_bits < 31, "Attempting to pack on too many bits");
		ACL_ASSERT(input >= 0.0F && input <= 1.0F, "Expected normalized unsigned input value: %f", input);
		const uint32_t max_value = (1U << num_bits) - 1;
		return static_cast<uint32_t>(rtm::scalar_round_symmetric(input * rtm::scalar_safe_to_float(max_value)));
	}

	/// Converts an unsigned integer that pack_scalar_unsigned wrote back to a value in the range [0.0, 1.0].
	ACL_NO_DISCARD inline float unpack_scalar_unsigned(uint32_t input, uint32_t num_bits)
	{
		ACL_ASSERT(num_bits < 31, "Attempting to unpack from too many bits");
		const uint32_t max_value = (1U << num_bits) - 1;
		ACL_ASSERT(input <= max_value, "Input value too large: %ull", input);
		// For performance reasons, unpacking is faster when multiplying with the reciprocal
		const float inv_max_value = 1.0F / rtm::scalar_safe_to_float(max_value);
		return rtm::scalar_safe_to_float(input) * inv_max_value;
	}

	/// Quantizes a value in the range [-1.0, 1.0] to an unsigned integer with the given number of bits.
	/// The number of bits must be less than 31.
	ACL_NO_DISCARD inline uint32_t pack_scalar_signed(float input, uint32_t num_bits)
	{
		return pack_scalar_unsigned((input * 0.5F) + 0.5F, num_bits);
	}

	/// Converts an unsigned integer that pack_scalar_signed wrote back to a value in the range [-1.0, 1.0].
	ACL_NO_DISCARD inline float unpack_scalar_signed(uint32_t input, uint32_t num_bits)
	{
		return (unpack_scalar_unsigned(input, num_bits) * 2.0F) - 1.0F;
	}

	/// Assumes `vector_data` is in big-endian bit order and is padded to load up to 8 bytes from it.
	ACL_NO_DISCARD inline rtm::scalarf RTM_SIMD_CALL unpack_scalarf_32_unsafe_be(const uint8_t* vector_data, uint32_t bit_offset)
	{
#if defined(RTM_SSE2_INTRINSICS)
		const uint32_t byte_offset = bit_offset / 8;
		const uint32_t shift_offset = bit_offset % 8;
		uint64_t vector_u64 = unaligned_load<uint64_t>(vector_data + byte_offset + 0);
		vector_u64 = byte_swap(vector_u64);
		vector_u64 <<= shift_offset;
		vector_u64 >>= 32;

		const uint32_t x32 = uint32_t(vector_u64);

		return rtm::scalarf{ _mm_castsi128_ps(_mm_set1_epi32(static_cast<int32_t>(x32))) };
#elif defined(RTM_NEON_INTRINSICS)
		const uint32_t byte_offset = bit_offset / 8;
		const uint32_t shift_offset = bit_offset % 8;
		uint64_t vector_u64 = unaligned_load<uint64_t>(vector_data + byte_offset + 0);
		vector_u64 = byte_swap(vector_u64);
		vector_u64 <<= shift_offset;
		vector_u64 >>= 32;

		const uint64_t x64 = vector_u64;

		const uint32x2_t xy = vcreate_u32(x64);
		return vget_lane_f32(vreinterpret_f32_u32(xy), 0);
#elif defined(RTM_WASM128_INTRINSICS)
		const uint32_t byte_offset = bit_offset / 8;
		const uint32_t shift_offset = bit_offset % 8;

		// Load 8 bytes and reverse them (WASM has no byte swap instruction)
		const v128_t raw_bytes = wasm_v128_load64_zero(vector_data + byte_offset);
		v128_t value_u64 = wasm_i8x16_shuffle(raw_bytes, raw_bytes, 7, 6, 5, 4, 3, 2, 1, 0, 7, 6, 5, 4, 3, 2, 1, 0);

		// Shift out the extra bits
		value_u64 = wasm_i64x2_shl(value_u64, shift_offset);

		// As u64, we have: {x, x}, but when we cast to u32, we get: {_, x, _, x}
		return wasm_f32x4_extract_lane(value_u64, 1);
#else
		const uint32_t byte_offset = bit_offset / 8;
		const uint32_t shift_offset = bit_offset % 8;
		uint64_t vector_u64 = unaligned_load<uint64_t>(vector_data + byte_offset + 0);
		vector_u64 = byte_swap(vector_u64);
		vector_u64 <<= shift_offset;
		vector_u64 >>= 32;

		const uint64_t x64 = vector_u64;

		const float x = aligned_load<float>(&x64);

		return rtm::scalar_set(x);
#endif
	}

	/// Assumes `vector_data` is in little-endian bit order and is padded to load up to 8 bytes from it.
	ACL_NO_DISCARD inline rtm::scalarf RTM_SIMD_CALL unpack_scalarf_32_unsafe_le(const uint8_t* vector_data, uint32_t bit_offset)
	{
		const uint32_t byte_offset = bit_offset / 8U;
		const uint32_t shift_offset = bit_offset % 8U;
		const uint64_t vector_u64 = unaligned_load<uint64_t>(vector_data + byte_offset);
		const uint32_t x32 = static_cast<uint32_t>(vector_u64 >> shift_offset);

#if defined(RTM_SSE2_INTRINSICS)
		return rtm::scalarf{ _mm_castsi128_ps(_mm_set1_epi32(static_cast<int32_t>(x32))) };
#else
		float x;
		std::memcpy(&x, &x32, sizeof(float));
		return rtm::scalar_set(x);
#endif
	}

	/// Assumes `vector_data` is in big-endian bit order and is padded to load up to 8 bytes from it.
	/// \deprecated Use unpack_scalarf_32_unsafe_be or unpack_scalarf_32_unsafe_le instead; to be removed in v2.4.
	ACL_NO_DISCARD ACL_DEPRECATED("Use 'unpack_scalarf_32_unsafe_be' or 'unpack_scalarf_32_unsafe_le' instead, to be removed in v2.4")
	inline rtm::scalarf RTM_SIMD_CALL unpack_scalarf_32_unsafe(const uint8_t* vector_data, uint32_t bit_offset)
	{
		return unpack_scalarf_32_unsafe_be(vector_data, bit_offset);
	}

	/// Assumes `vector_data` is in big-endian bit order and is padded to load up to 8 bytes from it.
	ACL_NO_DISCARD inline rtm::scalarf RTM_SIMD_CALL unpack_scalarf_uXX_unsafe_be(uint32_t num_bits, const uint8_t* vector_data, uint32_t bit_offset)
	{
		ACL_ASSERT(num_bits <= 23, "This function does not support reading more than 23 bits per component");

		struct PackedTableEntry
		{
			explicit constexpr PackedTableEntry(uint8_t num_bits_)
				: max_value(num_bits_ == 0 ? 1.0F : (1.0F / float((1 << num_bits_) - 1)))
				, mask((1U << num_bits_) - 1)
			{}

			float max_value;
			uint32_t mask;
		};

		alignas(64) static constexpr PackedTableEntry k_packed_constants[24] =
		{
			PackedTableEntry(0), PackedTableEntry(1), PackedTableEntry(2), PackedTableEntry(3),
			PackedTableEntry(4), PackedTableEntry(5), PackedTableEntry(6), PackedTableEntry(7),
			PackedTableEntry(8), PackedTableEntry(9), PackedTableEntry(10), PackedTableEntry(11),
			PackedTableEntry(12), PackedTableEntry(13), PackedTableEntry(14), PackedTableEntry(15),
			PackedTableEntry(16), PackedTableEntry(17), PackedTableEntry(18), PackedTableEntry(19),
			PackedTableEntry(20), PackedTableEntry(21), PackedTableEntry(22), PackedTableEntry(23),
		};

#if defined(RTM_SSE2_INTRINSICS)
		const uint32_t bit_shift = 32 - num_bits;
		const uint32_t mask = k_packed_constants[num_bits].mask;
		const __m128 inv_max_value = _mm_load_ps1(&k_packed_constants[num_bits].max_value);

		uint32_t byte_offset = bit_offset / 8;
		uint32_t vector_u32 = unaligned_load<uint32_t>(vector_data + byte_offset);
		vector_u32 = byte_swap(vector_u32);
		const uint32_t x32 = (vector_u32 >> (bit_shift - (bit_offset % 8)));

		const __m128 value = _mm_cvtsi32_ss(inv_max_value, static_cast<int32_t>(x32 & mask));
		return rtm::scalarf{ _mm_mul_ss(value, inv_max_value) };
#elif defined(RTM_NEON_INTRINSICS)
		const uint32_t bit_shift = 32 - num_bits;
		const uint32_t mask = k_packed_constants[num_bits].mask;
		const float inv_max_value = k_packed_constants[num_bits].max_value;

		uint32_t byte_offset = bit_offset / 8;
		uint32_t vector_u32 = unaligned_load<uint32_t>(vector_data + byte_offset);
		vector_u32 = byte_swap(vector_u32);
		const uint32_t x32 = (vector_u32 >> (bit_shift - (bit_offset % 8)));

		const int32_t value_u32 = static_cast<int32_t>(x32 & mask);
		const float value_f32 = static_cast<float>(value_u32);
		return value_f32 * inv_max_value;
#elif defined(RTM_WASM128_INTRINSICS)
		const float inv_max_value = k_packed_constants[num_bits].max_value;

		const uint32_t byte_offset = bit_offset / 8;
		const uint32_t shift_offset = bit_offset % 8;

		// The value uses at most 7 + 23 = 30 bits, load 4 bytes and reverse them (WASM has no byte swap instruction)
		const v128_t raw_bytes = wasm_v128_load32_zero(vector_data + byte_offset);
		v128_t value_u32 = wasm_i8x16_shuffle(raw_bytes, raw_bytes, 3, 2, 1, 0, 3, 2, 1, 0, 3, 2, 1, 0, 3, 2, 1, 0);

		// Shift left to truncate the extra leading bits
		value_u32 = wasm_i32x4_shl(value_u32, shift_offset);

		// Shift right to bring the value to the bottom
		// We shift twice because a shift of 32 bits is a shift of 0 bits with WASM SIMD, and 0 bits must give 0
		value_u32 = wasm_u32x4_shr(wasm_u32x4_shr(value_u32, 31 - num_bits), 1);

		const v128_t value_f32 = wasm_f32x4_convert_i32x4(value_u32);
		return wasm_f32x4_extract_lane(value_f32, 0) * inv_max_value;
#else
		const uint32_t bit_shift = 32 - num_bits;
		const uint32_t mask = k_packed_constants[num_bits].mask;
		const float inv_max_value = k_packed_constants[num_bits].max_value;

		uint32_t byte_offset = bit_offset / 8;
		uint32_t vector_u32 = unaligned_load<uint32_t>(vector_data + byte_offset);
		vector_u32 = byte_swap(vector_u32);
		const uint32_t x32 = (vector_u32 >> (bit_shift - (bit_offset % 8))) & mask;

		return rtm::scalar_set(static_cast<float>(x32) * inv_max_value);
#endif
	}

	/// Assumes `vector_data` is in little-endian bit order and is padded to load up to 8 bytes from it.
	ACL_NO_DISCARD inline rtm::scalarf RTM_SIMD_CALL unpack_scalarf_uXX_unsafe_le(uint32_t num_bits, const uint8_t* vector_data, uint32_t bit_offset)
	{
		ACL_ASSERT(num_bits <= 23U, "This function does not support reading more than 23 bits per component");

		struct PackedTableEntry
		{
			explicit constexpr PackedTableEntry(uint8_t num_bits_)
				: max_value(num_bits_ == 0U ? 1.0F : (1.0F / float((1U << num_bits_) - 1U)))
				, mask((1U << num_bits_) - 1U)
			{}

			float max_value;
			uint32_t mask;
		};

		alignas(64) static constexpr PackedTableEntry k_packed_constants[24] =
		{
			PackedTableEntry(0), PackedTableEntry(1), PackedTableEntry(2), PackedTableEntry(3),
			PackedTableEntry(4), PackedTableEntry(5), PackedTableEntry(6), PackedTableEntry(7),
			PackedTableEntry(8), PackedTableEntry(9), PackedTableEntry(10), PackedTableEntry(11),
			PackedTableEntry(12), PackedTableEntry(13), PackedTableEntry(14), PackedTableEntry(15),
			PackedTableEntry(16), PackedTableEntry(17), PackedTableEntry(18), PackedTableEntry(19),
			PackedTableEntry(20), PackedTableEntry(21), PackedTableEntry(22), PackedTableEntry(23),
		};

		const uint32_t mask = k_packed_constants[num_bits].mask;
		const uint32_t byte_offset = bit_offset / 8U;
		const uint32_t vector_u32 = unaligned_load<uint32_t>(vector_data + byte_offset);
		const uint32_t x32 = (vector_u32 >> (bit_offset % 8U)) & mask;

#if defined(RTM_SSE2_INTRINSICS)
		const __m128 inv_max_value = _mm_load_ps1(&k_packed_constants[num_bits].max_value);
		const __m128 value = _mm_cvtsi32_ss(inv_max_value, static_cast<int32_t>(x32));
		return rtm::scalarf{ _mm_mul_ss(value, inv_max_value) };
#else
		const float inv_max_value = k_packed_constants[num_bits].max_value;
		return rtm::scalar_set(static_cast<float>(x32) * inv_max_value);
#endif
	}

	/// Assumes `vector_data` is in big-endian bit order and is padded to load up to 8 bytes from it.
	/// \deprecated Use unpack_scalarf_uXX_unsafe_be or unpack_scalarf_uXX_unsafe_le instead; to be removed in v2.4.
	ACL_NO_DISCARD ACL_DEPRECATED("Use 'unpack_scalarf_uXX_unsafe_be' or 'unpack_scalarf_uXX_unsafe_le' instead, to be removed in v2.4")
	inline rtm::scalarf RTM_SIMD_CALL unpack_scalarf_uXX_unsafe(uint32_t num_bits, const uint8_t* vector_data, uint32_t bit_offset)
	{
		return unpack_scalarf_uXX_unsafe_be(num_bits, vector_data, bit_offset);
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
