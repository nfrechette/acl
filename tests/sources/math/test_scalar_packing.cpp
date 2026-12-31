////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2018 Nicholas Frechette & Animation Compression Library contributors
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

#include "catch2.impl.h"

#include <acl/core/impl/variable_bit_rates.h>
#include <acl/math/scalar_packing.h>
#include <acl/math/vector4_packing.h>

using namespace acl;
using namespace rtm;

namespace
{
	struct UnalignedBuffer
	{
		uint32_t padding0;
		uint16_t padding1;
		uint8_t buffer[250];
	};
	static_assert((offsetof(UnalignedBuffer, buffer) % 2) == 0, "Minimum packing alignment is 2");
}

TEST_CASE("scalar packing math", "[math][scalar][packing]")
{
	const float threshold = 1.0E-6F;

	const uint8_t max_num_bits = 23;
	for (uint8_t num_bits = 1; num_bits < max_num_bits; ++num_bits)
	{
		const uint32_t max_value = (1U << num_bits) - 1;

		CHECK(pack_scalar_unsigned(0.0F, num_bits) == 0);
		CHECK(pack_scalar_unsigned(1.0F, num_bits) == max_value);
		CHECK(unpack_scalar_unsigned(0, num_bits) == 0.0F);
		CHECK(rtm::scalar_near_equal(unpack_scalar_unsigned(max_value, num_bits), 1.0F, threshold));

		CHECK(pack_scalar_signed(-1.0F, num_bits) == 0);
		CHECK(pack_scalar_signed(1.0F, num_bits) == max_value);
		CHECK(unpack_scalar_signed(0, num_bits) == -1.0F);
		CHECK(rtm::scalar_near_equal(unpack_scalar_signed(max_value, num_bits), 1.0F, threshold));

		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < max_value; ++value)
		{
			const float unpacked0 = unpack_scalar_unsigned(value, num_bits);
			const uint32_t packed0 = pack_scalar_unsigned(unpacked0, num_bits);
			if (packed0 != value || unpacked0 < 0.0F || unpacked0 > 1.0F)
				num_errors++;

			const float unpacked1 = unpack_scalar_signed(value, num_bits);
			const uint32_t packed1 = pack_scalar_signed(unpacked1, num_bits);
			if (packed1 != value || unpacked1 < -1.0F || unpacked1 > 1.0F)
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("unpack_scalarf_32_unsafe", "[math][scalar][packing]")
{
	{
		UnalignedBuffer tmp0_be;
		UnalignedBuffer tmp0_le;
		UnalignedBuffer tmp1;
		vector4f vec0 = vector_set(6123.123812F, 19237.01293127F, 0.913912387F, 0.1816253F);
		pack_vector4_128(vec0, &tmp0_le.buffer[0]);
		pack_vector4_128(vec0, &tmp0_be.buffer[0]);

		uint32_t x = unaligned_load<uint32_t>(&tmp0_be.buffer[0]);
		x = byte_swap(x);
		unaligned_write(x, &tmp0_be.buffer[0]);

		uint32_t y = unaligned_load<uint32_t>(&tmp0_be.buffer[4]);
		y = byte_swap(y);
		unaligned_write(y, &tmp0_be.buffer[4]);

		const uint8_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };
		uint32_t num_errors = 0;
		for (uint8_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
		{
			const uint8_t offset = offsets[offset_idx];

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_be(&tmp1.buffer[0], offset, &tmp0_be.buffer[0], 0, 32);
			scalarf scalar1 = unpack_scalarf_32_unsafe_be(&tmp1.buffer[0], offset);
			if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-6F))
				num_errors++;

			ACL_IMPL_DEPRECATION_WARNING_PUSH
			scalarf scalar_deprecated = unpack_scalarf_32_unsafe(&tmp1.buffer[0], offset);
			ACL_IMPL_DEPRECATION_WARNING_POP
			if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar_deprecated), 1.0E-6F))
				num_errors++;

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_be(&tmp1.buffer[0], offset, &tmp0_be.buffer[4], 0, 32);
			scalar1 = unpack_scalarf_32_unsafe_be(&tmp1.buffer[0], offset);
			if (!scalar_near_equal(vector_get_y(vec0), scalar_cast(scalar1), 1.0E-6F))
				num_errors++;

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_le(&tmp1.buffer[0], offset, &tmp0_le.buffer[0], 0, 32);
			scalar1 = unpack_scalarf_32_unsafe_le(&tmp1.buffer[0], offset);
			if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-6F))
				num_errors++;

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_le(&tmp1.buffer[0], offset, &tmp0_le.buffer[4], 0, 32);
			scalar1 = unpack_scalarf_32_unsafe_le(&tmp1.buffer[0], offset);
			if (!scalar_near_equal(vector_get_y(vec0), scalar_cast(scalar1), 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

static uint32_t test_unpack_scalarf_uXX_unsafe(uint32_t start_bit_rate, uint32_t end_bit_rate)
{
	const uint32_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };

	UnalignedBuffer tmp0;
	alignas(16) uint8_t buffer[64] = {};

	uint32_t num_errors = 0;

	for (uint32_t bit_rate = start_bit_rate; bit_rate < end_bit_rate; ++bit_rate)
	{
		uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);
		uint32_t max_value = (1U << num_bits) - 1;
		for (uint32_t value = 0; value <= max_value; ++value)
		{
			const float value_unsigned = scalar_clamp(unpack_scalar_unsigned(value, num_bits), 0.0F, 1.0F);
			vector4f vec0 = vector_set(value_unsigned, value_unsigned, value_unsigned);

			// Big-endian
			pack_vector2_uXX_unsafe_be(vec0, num_bits, &buffer[0]);
			scalarf scalar1 = unpack_scalarf_uXX_unsafe_be(num_bits, &buffer[0], 0);
			if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_be(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 2);
				scalar1 = unpack_scalarf_uXX_unsafe_be(num_bits, &tmp0.buffer[0], offset);
				if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-6F))
					num_errors++;
			}

			// Little-endian
			pack_vector2_uXX_unsafe_le(vec0, num_bits, &buffer[0]);
			scalar1 = unpack_scalarf_uXX_unsafe_le(num_bits, &buffer[0], 0);
			if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_le(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 2);
				scalar1 = unpack_scalarf_uXX_unsafe_le(num_bits, &tmp0.buffer[0], offset);
				if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-6F))
					num_errors++;
			}
		}
	}

	// Deprecated alias smoke check
	{
		const uint32_t num_bits = 11U;
		const vector4f vec0 = vector_set(0.375F, 0.75F, 0.0F);
		pack_vector2_uXX_unsafe_be(vec0, num_bits, &buffer[0]);
		ACL_IMPL_DEPRECATION_WARNING_PUSH
		const scalarf scalar1 = unpack_scalarf_uXX_unsafe(num_bits, &buffer[0], 0);
		ACL_IMPL_DEPRECATION_WARNING_POP
		if (!scalar_near_equal(vector_get_x(vec0), scalar_cast(scalar1), 1.0E-3F))
			num_errors++;
	}

	return num_errors;
}

TEST_CASE("unpack_scalarf_uXX_unsafe part0", "[math][scalar][packing]")
{
	uint32_t num_errors = test_unpack_scalarf_uXX_unsafe(1, acl_impl::k_highest_bit_rate - 1);
	CHECK(num_errors == 0);
}

TEST_CASE("unpack_scalarf_uXX_unsafe part1", "[math][scalar][packing]")
{
	uint32_t num_errors = test_unpack_scalarf_uXX_unsafe(acl_impl::k_highest_bit_rate - 1, acl_impl::k_highest_bit_rate);
	CHECK(num_errors == 0);
}
