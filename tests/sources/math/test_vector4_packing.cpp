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
#include <acl/math/vector4_packing.h>

#include <rtm/scalarf.h>

#include <cstring>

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

TEST_CASE("pack_vector4_128", "[math][vector4][packing]")
{
	{
		UnalignedBuffer tmp;
		vector4f vec0 = vector_set(6123.123812F, 19237.01293127F, 1891.019231829F, 0.913912387F);
		pack_vector4_128(vec0, &tmp.buffer[0]);
		vector4f vec1 = unpack_vector4_128(&tmp.buffer[0]);
		CHECK(std::memcmp(&vec0, &vec1, sizeof(vector4f)) == 0);
	}

	{
		UnalignedBuffer tmp0_be;
		UnalignedBuffer tmp0_le;
		UnalignedBuffer tmp1;
		vector4f vec0 = vector_set(6123.123812F, 19237.01293127F, 1891.019231829F, 0.913912387F);
		pack_vector4_128(vec0, &tmp0_le.buffer[0]);
		pack_vector4_128(vec0, &tmp0_be.buffer[0]);

		uint32_t x = unaligned_load<uint32_t>(&tmp0_be.buffer[0]);
		x = byte_swap(x);
		unaligned_write(x, &tmp0_be.buffer[0]);

		uint32_t y = unaligned_load<uint32_t>(&tmp0_be.buffer[4]);
		y = byte_swap(y);
		unaligned_write(y, &tmp0_be.buffer[4]);

		uint32_t z = unaligned_load<uint32_t>(&tmp0_be.buffer[8]);
		z = byte_swap(z);
		unaligned_write(z, &tmp0_be.buffer[8]);

		uint32_t w = unaligned_load<uint32_t>(&tmp0_be.buffer[12]);
		w = byte_swap(w);
		unaligned_write(w, &tmp0_be.buffer[12]);

		const uint8_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };
		uint32_t num_errors = 0;
		for (uint8_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
		{
			const uint8_t offset = offsets[offset_idx];

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_be(&tmp1.buffer[0], offset, &tmp0_be.buffer[0], 0, 128);
			vector4f vec1 = unpack_vector4_128_unsafe_be(&tmp1.buffer[0], offset);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_le(&tmp1.buffer[0], offset, &tmp0_le.buffer[0], 0, 128);
			vec1 = unpack_vector4_128_unsafe_le(&tmp1.buffer[0], offset);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("pack_vector4_64", "[math][vector4][packing]")
{
	{
		UnalignedBuffer tmp;
		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < 65536; ++value)
		{
			const float value_signed = unpack_scalar_signed(value, 16);
			const float value_unsigned = unpack_scalar_unsigned(value, 16);

			vector4f vec0 = vector_set(value_signed);
			pack_vector4_64(vec0, false, &tmp.buffer[0]);
			vector4f vec1 = unpack_vector4_64(&tmp.buffer[0], false);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned);
			pack_vector4_64(vec0, true, &tmp.buffer[0]);
			vec1 = unpack_vector4_64(&tmp.buffer[0], true);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("pack_vector4_32", "[math][vector4][packing]")
{
	{
		UnalignedBuffer tmp;
		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < 256; ++value)
		{
			const float value_signed = scalar_min(unpack_scalar_signed(value, 8), 1.0F);
			const float value_unsigned = scalar_min(unpack_scalar_unsigned(value, 8), 1.0F);

			vector4f vec0 = vector_set(value_signed);
			pack_vector4_32(vec0, false, &tmp.buffer[0]);
			vector4f vec1 = unpack_vector4_32(&tmp.buffer[0], false);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned);
			pack_vector4_32(vec0, true, &tmp.buffer[0]);
			vec1 = unpack_vector4_32(&tmp.buffer[0], true);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

static uint32_t test_pack_vector4_XX(uint32_t start_bit_rate, uint32_t end_bit_rate)
{
	const uint32_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };

	const vector4f vzero = vector_set(0.0F);
	const vector4f vone = vector_set(1.0F);

	UnalignedBuffer tmp0;
	alignas(16) uint8_t buffer[64];
	uint32_t num_errors = 0;

	for (uint32_t bit_rate = start_bit_rate; bit_rate < end_bit_rate; ++bit_rate)
	{
		uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);
		uint32_t max_value = (1U << num_bits) - 1;

		// 4 values at a time to speed things up
		for (uint32_t value = 0; value <= max_value; value += 4)
		{
			vector4f vec0 = vector_clamp(vector_set(
				unpack_scalar_unsigned(value, num_bits),
				unpack_scalar_unsigned(std::min(value + 1, max_value), num_bits),
				unpack_scalar_unsigned(std::min(value + 2, max_value), num_bits),
				unpack_scalar_unsigned(std::min(value + 3, max_value), num_bits)), vzero, vone);

			pack_vector4_uXX_unsafe_be(vec0, num_bits, &buffer[0]);
			vector4f vec1 = unpack_vector4_uXX_unsafe_be(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_be(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 4);
				vec1 = unpack_vector4_uXX_unsafe_be(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
					num_errors++;
			}

			pack_vector4_uXX_unsafe_le(vec0, num_bits, &buffer[0]);
			vec1 = unpack_vector4_uXX_unsafe_le(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_le(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 4);
				vec1 = unpack_vector4_uXX_unsafe_le(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal(vec0, vec1, 1.0E-6F))
					num_errors++;
			}
		}
	}

	return num_errors;
}

// Test is slow, split it into two parts, second highest bit rate on its own
// Highest bit rate is full precision float32, it uses a different function
TEST_CASE("pack_vector4_XX part0", "[math][vector4][packing]")
{
	// Test every possible input up to second highest bit rate
	uint32_t num_errors = test_pack_vector4_XX(1, acl_impl::k_highest_bit_rate - 1);
	CHECK(num_errors == 0);
}

TEST_CASE("pack_vector4_XX part1", "[math][vector4][packing]")
{
	// Test every possible input for second highest bit rate
	uint32_t num_errors = test_pack_vector4_XX(acl_impl::k_highest_bit_rate - 1, acl_impl::k_highest_bit_rate);
	CHECK(num_errors == 0);
}

TEST_CASE("pack_vector3_96", "[math][vector4][packing]")
{
	{
		UnalignedBuffer tmp0_be;
		UnalignedBuffer tmp0_le;
		UnalignedBuffer tmp1;
		vector4f vec0 = vector_set(6123.123812F, 19237.01293127F, 0.913912387F);
		pack_vector3_96(vec0, &tmp0_le.buffer[0]);
		pack_vector3_96(vec0, &tmp0_be.buffer[0]);
		vector4f vec1 = unpack_vector3_96_unsafe(&tmp0_le.buffer[0]);
		CHECK(vector_all_near_equal3(vec0, vec1, 1.0E-6F));

		uint32_t x = unaligned_load<uint32_t>(&tmp0_be.buffer[0]);
		x = byte_swap(x);
		unaligned_write(x, &tmp0_be.buffer[0]);

		uint32_t y = unaligned_load<uint32_t>(&tmp0_be.buffer[4]);
		y = byte_swap(y);
		unaligned_write(y, &tmp0_be.buffer[4]);

		uint32_t z = unaligned_load<uint32_t>(&tmp0_be.buffer[8]);
		z = byte_swap(z);
		unaligned_write(z, &tmp0_be.buffer[8]);

		const uint8_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };
		uint32_t num_errors = 0;
		for (uint8_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
		{
			const uint8_t offset = offsets[offset_idx];

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_be(&tmp1.buffer[0], offset, &tmp0_be.buffer[0], 0, 96);
			vec1 = unpack_vector3_96_unsafe_be(&tmp1.buffer[0], offset);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_le(&tmp1.buffer[0], offset, &tmp0_le.buffer[0], 0, 96);
			vec1 = unpack_vector3_96_unsafe_le(&tmp1.buffer[0], offset);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("pack_vector3_48", "[math][vector4][packing]")
{
	{
		UnalignedBuffer tmp0;
		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < 65536; ++value)
		{
			const float value_signed = unpack_scalar_signed(value, 16);
			const float value_unsigned = unpack_scalar_unsigned(value, 16);

			vector4f vec0 = vector_set(value_signed, value_signed, value_signed);
			pack_vector3_s48_unsafe(vec0, &tmp0.buffer[0]);
			vector4f vec1 = unpack_vector3_s48_unsafe(&tmp0.buffer[0]);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned, value_unsigned, value_unsigned);
			pack_vector3_u48_unsafe(vec0, &tmp0.buffer[0]);
			vec1 = unpack_vector3_u48_unsafe(&tmp0.buffer[0]);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("decay_vector3_48", "[math][vector4][decay]")
{
	{
		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < 65536; ++value)
		{
			const float value_signed = unpack_scalar_signed(value, 16);
			const float value_unsigned = unpack_scalar_unsigned(value, 16);

			vector4f vec0 = vector_set(value_signed, value_signed, value_signed);
			vector4f vec1 = decay_vector3_s48(vec0);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned, value_unsigned, value_unsigned);
			vec1 = decay_vector3_u48(vec0);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("pack_vector3_32", "[math][vector4][packing]")
{
	{
		const uint8_t num_bits_xy = 11;
		const uint8_t num_bits_z = 10;
		const uint32_t max_value_xy = (1 << num_bits_xy) - 1;

		UnalignedBuffer tmp0;
		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < max_value_xy; ++value)
		{
			const uint32_t value_xy = value;
			const uint32_t value_z = value % (1 << num_bits_z);
			const float value_signed_xy = unpack_scalar_signed(value_xy, num_bits_xy);
			const float value_signed_z = unpack_scalar_signed(value_z, num_bits_z);
			const float value_unsigned_xy = unpack_scalar_unsigned(value_xy, num_bits_xy);
			const float value_unsigned_z = unpack_scalar_unsigned(value_z, num_bits_z);

			vector4f vec0 = vector_set(value_signed_xy, value_signed_xy, value_signed_z);
			pack_vector3_32(vec0, 11, 11, 10, false, &tmp0.buffer[0]);
			vector4f vec1 = unpack_vector3_32(11, 11, 10, false, &tmp0.buffer[0]);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned_xy, value_unsigned_xy, value_unsigned_z);
			pack_vector3_32(vec0, 11, 11, 10, true, &tmp0.buffer[0]);
			vec1 = unpack_vector3_32(11, 11, 10, true, &tmp0.buffer[0]);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("decay_vector3_32", "[math][vector4][decay]")
{
	{
		const uint8_t num_bits_xy = 11;
		const uint8_t num_bits_z = 10;
		const uint32_t max_value_xy = (1 << num_bits_xy) - 1;

		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < max_value_xy; ++value)
		{
			const uint32_t value_xy = value;
			const uint32_t value_z = value % (1 << num_bits_z);
			const float value_signed_xy = unpack_scalar_signed(value_xy, num_bits_xy);
			const float value_signed_z = unpack_scalar_signed(value_z, num_bits_z);
			const float value_unsigned_xy = unpack_scalar_unsigned(value_xy, num_bits_xy);
			const float value_unsigned_z = unpack_scalar_unsigned(value_z, num_bits_z);

			vector4f vec0 = vector_set(value_signed_xy, value_signed_xy, value_signed_z);
			vector4f vec1 = decay_vector3_s32(vec0, num_bits_xy, num_bits_xy, num_bits_z);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned_xy, value_unsigned_xy, value_unsigned_z);
			vec1 = decay_vector3_u32(vec0, num_bits_xy, num_bits_xy, num_bits_z);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

TEST_CASE("pack_vector3_24", "[math][vector4][packing]")
{
	{
		UnalignedBuffer tmp0;
		uint32_t num_errors = 0;
		for (uint32_t value = 0; value < 256; ++value)
		{
			const float value_signed = scalar_min(unpack_scalar_signed(value, 8), 1.0F);
			const float value_unsigned = scalar_min(unpack_scalar_unsigned(value, 8), 1.0F);

			vector4f vec0 = vector_set(value_signed, value_signed, value_signed);
			pack_vector3_s24_unsafe(vec0, &tmp0.buffer[0]);
			vector4f vec1 = unpack_vector3_s24_unsafe(&tmp0.buffer[0]);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_set(value_unsigned, value_unsigned, value_unsigned);
			pack_vector3_u24_unsafe(vec0, &tmp0.buffer[0]);
			vec1 = unpack_vector3_u24_unsafe(&tmp0.buffer[0]);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

static uint32_t test_pack_vector3_XX(uint32_t start_bit_rate, uint32_t end_bit_rate)
{
	const uint32_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };

	const vector4f vzero = vector_set(0.0F);
	const vector4f vone = vector_set(1.0F);
	const vector4f vneg_one = vector_set(-1.0F);

	UnalignedBuffer tmp0;
	alignas(16) uint8_t buffer[64];

	uint32_t num_errors = 0;

	for (uint32_t bit_rate = start_bit_rate; bit_rate < end_bit_rate; ++bit_rate)
	{
		uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);
		uint32_t max_value = (1U << num_bits) - 1;

		// 3 values at a time to speed things up
		for (uint32_t value = 0; value <= max_value; value += 3)
		{
			vector4f vec0 = vector_clamp(vector_set(
				unpack_scalar_unsigned(value, num_bits),
				unpack_scalar_unsigned(std::min(value + 1, max_value), num_bits),
				unpack_scalar_unsigned(std::min(value + 2, max_value), num_bits)), vzero, vone);

			pack_vector3_uXX_unsafe_be(vec0, num_bits, &buffer[0]);
			vector4f vec1 = unpack_vector3_uXX_unsafe_be(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_be(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 3);
				vec1 = unpack_vector3_uXX_unsafe_be(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
					num_errors++;
			}

			pack_vector3_uXX_unsafe_le(vec0, num_bits, &buffer[0]);
			vec1 = unpack_vector3_uXX_unsafe_le(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_le(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 3);
				vec1 = unpack_vector3_uXX_unsafe_le(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
					num_errors++;
			}

			vec0 = vector_clamp(vector_set(
				unpack_scalar_signed(value, num_bits),
				unpack_scalar_signed(std::min(value + 1, max_value), num_bits),
				unpack_scalar_signed(std::min(value + 2, max_value), num_bits)), vneg_one, vone);

			pack_vector3_sXX_unsafe_be(vec0, num_bits, &buffer[0]);
			vec1 = unpack_vector3_sXX_unsafe_be(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_be(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 3);
				vec1 = unpack_vector3_sXX_unsafe_be(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
					num_errors++;
			}

			pack_vector3_sXX_unsafe_le(vec0, num_bits, &buffer[0]);
			vec1 = unpack_vector3_sXX_unsafe_le(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_le(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 3);
				vec1 = unpack_vector3_sXX_unsafe_le(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
					num_errors++;
			}
		}
	}

	return num_errors;
}

// Test is slow, split it into two parts, second highest bit rate on its own
// Highest bit rate is full precision float32, it uses a different function
TEST_CASE("pack_vector3_XX part0", "[math][vector4][packing]")
{
	// Test every possible input up to second highest bit rate
	uint32_t num_errors = test_pack_vector3_XX(1, acl_impl::k_highest_bit_rate - 1);
	CHECK(num_errors == 0);
}

TEST_CASE("pack_vector3_XX part1", "[math][vector4][packing]")
{
	// Test every possible input for second highest bit rate
	uint32_t num_errors = test_pack_vector3_XX(acl_impl::k_highest_bit_rate - 1, acl_impl::k_highest_bit_rate);
	CHECK(num_errors == 0);
}

TEST_CASE("decay_vector3_XX", "[math][vector4][decay]")
{
	const vector4f vzero = vector_set(0.0F);
	const vector4f vone = vector_set(1.0F);
	const vector4f vneg_one = vector_set(-1.0F);

	uint32_t num_errors = 0;

	for (uint8_t bit_rate = 1; bit_rate < acl_impl::k_highest_bit_rate; ++bit_rate)
	{
		uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);
		uint32_t max_value = (1U << num_bits) - 1;

		// 3 values at a time to speed things up
		for (uint32_t value = 0; value <= max_value; value += 3)
		{
			vector4f vec0 = vector_clamp(vector_set(
				unpack_scalar_signed(value, num_bits),
				unpack_scalar_signed(std::min(value + 1, max_value), num_bits),
				unpack_scalar_signed(std::min(value + 2, max_value), num_bits)), vneg_one, vone);

			vector4f vec1 = decay_vector3_sXX(vec0, num_bits);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;

			vec0 = vector_clamp(vector_set(
				unpack_scalar_unsigned(value, num_bits),
				unpack_scalar_unsigned(std::min(value + 1, max_value), num_bits),
				unpack_scalar_unsigned(std::min(value + 2, max_value), num_bits)), vzero, vone);

			vec1 = decay_vector3_uXX(vec0, num_bits);
			if (!vector_all_near_equal3(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
	}

	CHECK(num_errors == 0);
}

inline void RTM_SIMD_CALL pack_vector3_96_BE(rtm::vector4f_arg0 vector, uint8_t* out_vector_data)
{
	rtm::vector_store3(vector, out_vector_data);

	uint32_t x = unaligned_load<uint32_t>(out_vector_data + 0);
	x = byte_swap(x);
	unaligned_write(x, out_vector_data + 0);

	uint32_t y = unaligned_load<uint32_t>(out_vector_data + 4);
	y = byte_swap(y);
	unaligned_write(y, out_vector_data + 4);

	uint32_t z = unaligned_load<uint32_t>(out_vector_data + 8);
	z = byte_swap(z);
	unaligned_write(z, out_vector_data + 8);
}

static uint32_t test_unpack_vector3_mixed(uint32_t start_bit_rate, uint32_t end_bit_rate)
{
	const float error_threshold = 1.0E-6F;
	const uint32_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };

	const vector4f vzero = vector_set(0.0F);
	const vector4f vone = vector_set(1.0F);

	UnalignedBuffer tmp0;
	alignas(16) uint8_t buffer[64];

	uint32_t num_errors = 0;

	for (uint32_t bit_rate = start_bit_rate; bit_rate < end_bit_rate; ++bit_rate)
	{
		uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);

		uint32_t quantization_num_bits = std::min(num_bits, acl_impl::get_num_bits_at_bit_rate(acl_impl::k_highest_bit_rate - 1));
		uint32_t max_value = (1U << quantization_num_bits) - 1;

		// 3 values at a time to speed things up
		for (uint32_t value = 0; value <= max_value; value += 3)
		{
			vector4f vec0 = vector_clamp(vector_set(
				unpack_scalar_unsigned(value, quantization_num_bits),
				unpack_scalar_unsigned(std::min(value + 1, max_value), quantization_num_bits),
				unpack_scalar_unsigned(std::min(value + 2, max_value), quantization_num_bits)), vzero, vone);

			// Big-endian
			std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
			if (bit_rate == acl_impl::k_highest_bit_rate)
				pack_vector3_96_BE(vec0, &buffer[0]);
			else
				pack_vector3_uXX_unsafe_be(vec0, num_bits, &buffer[0]);

			vector4f vec1 = acl_impl::unpack_vector3_mixed_unsafe_be(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal3(vec0, vec1, error_threshold))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_be(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 3);
				vec1 = acl_impl::unpack_vector3_mixed_unsafe_be(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal3(vec0, vec1, error_threshold))
					num_errors++;
			}

			// Little-endian
			std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
			if (bit_rate == acl_impl::k_highest_bit_rate)
				pack_vector3_96(vec0, &buffer[0]);
			else
				pack_vector3_uXX_unsafe_le(vec0, num_bits, &buffer[0]);

			vec1 = acl_impl::unpack_vector3_mixed_unsafe_le(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal3(vec0, vec1, error_threshold))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_le(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 3);
				vec1 = acl_impl::unpack_vector3_mixed_unsafe_le(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal3(vec0, vec1, error_threshold))
					num_errors++;
			}

			// TODO no signed support, do we need it?
		}
	}

	return num_errors;
}

// Test is slow, split it into two parts, second highest bit rate on its own
// Highest bit rate is full precision float32, it uses a different function
TEST_CASE("unpack_vector3_mixed part0", "[math][vector4][packing]")
{
	// Test every possible input up to second highest bit rate
	uint32_t num_errors = test_unpack_vector3_mixed(1, acl_impl::k_highest_bit_rate - 1);
	CHECK(num_errors == 0);
}

TEST_CASE("unpack_vector3_mixed part1", "[math][vector4][packing]")
{
	// Test every possible input for top 3 highest bit rates
	uint32_t num_errors = test_unpack_vector3_mixed(acl_impl::k_highest_bit_rate - 1, acl_impl::k_num_bit_rates);
	CHECK(num_errors == 0);
}

TEST_CASE("pack_vector2_64", "[math][vector4][packing]")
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
			memcpy_bits_be(&tmp1.buffer[0], offset, &tmp0_be.buffer[0], 0, 64);
			vector4f vec1 = unpack_vector2_64_unsafe_be(&tmp1.buffer[0], offset);
			if (!vector_all_near_equal2(vec0, vec1, 1.0E-6F))
				num_errors++;

			std::memset(&tmp1.buffer[0], 0xFF, sizeof(tmp1.buffer));
			memcpy_bits_le(&tmp1.buffer[0], offset, &tmp0_le.buffer[0], 0, 64);
			vec1 = unpack_vector2_64_unsafe_le(&tmp1.buffer[0], offset);
			if (!vector_all_near_equal2(vec0, vec1, 1.0E-6F))
				num_errors++;
		}
		CHECK(num_errors == 0);
	}
}

static uint32_t test_pack_vector2_XX(uint32_t start_bit_rate, uint32_t end_bit_rate)
{
	const uint32_t offsets[] = { 0, 1, 5, 31, 32, 33, 63, 64, 65, 93 };

	const vector4f vzero = vector_set(0.0F);
	const vector4f vone = vector_set(1.0F);

	UnalignedBuffer tmp0;
	alignas(16) uint8_t buffer[64];

	uint32_t num_errors = 0;

	for (uint32_t bit_rate = start_bit_rate; bit_rate < end_bit_rate; ++bit_rate)
	{
		uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);
		uint32_t max_value = (1U << num_bits) - 1;

		// 2 values at a time to speed things up
		for (uint32_t value = 0; value <= max_value; value += 2)
		{
			vector4f vec0 = vector_clamp(vector_set(
				unpack_scalar_unsigned(value, num_bits),
				unpack_scalar_unsigned(std::min(value + 1, max_value), num_bits),
				0.0F), vzero, vone);

			pack_vector2_uXX_unsafe_be(vec0, num_bits, &buffer[0]);
			vector4f vec1 = unpack_vector2_uXX_unsafe_be(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal2(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_be(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 2);
				vec1 = unpack_vector2_uXX_unsafe_be(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal2(vec0, vec1, 1.0E-6F))
					num_errors++;
			}

			pack_vector2_uXX_unsafe_le(vec0, num_bits, &buffer[0]);
			vec1 = unpack_vector2_uXX_unsafe_le(num_bits, &buffer[0], 0);
			if (!vector_all_near_equal2(vec0, vec1, 1.0E-6F))
				num_errors++;

			for (size_t offset_idx = 0; offset_idx < get_array_size(offsets); ++offset_idx)
			{
				const uint32_t offset = offsets[offset_idx];

				std::memset(&tmp0.buffer[0], 0xFF, sizeof(tmp0.buffer));
				memcpy_bits_le(&tmp0.buffer[0], offset, &buffer[0], 0, size_t(num_bits) * 2);
				vec1 = unpack_vector2_uXX_unsafe_le(num_bits, &tmp0.buffer[0], offset);
				if (!vector_all_near_equal2(vec0, vec1, 1.0E-6F))
					num_errors++;
			}
		}
	}

	return num_errors;
}

// Test is slow, split it into two parts, second highest bit rate on its own
// Highest bit rate is full precision float32, it uses a different function
TEST_CASE("pack_vector2_XX part0", "[math][vector4][packing]")
{
	// Test every possible input up to second highest bit rate
	uint32_t num_errors = test_pack_vector2_XX(1, acl_impl::k_highest_bit_rate - 1);
	CHECK(num_errors == 0);
}

TEST_CASE("pack_vector2_XX part1", "[math][vector4][packing]")
{
	// Test every possible input for second highest bit rate
	uint32_t num_errors = test_pack_vector2_XX(acl_impl::k_highest_bit_rate - 1, acl_impl::k_highest_bit_rate);
	CHECK(num_errors == 0);
}

TEST_CASE("misc vector4 packing", "[math][vector4][packing]")
{
	CHECK(get_packed_vector_size(vector_format8::vector3f_full) == 12);

	// Smoke check deprecated unsuffixed aliases against the explicit _be helpers
	alignas(16) uint8_t buf0[64] = {};
	alignas(16) uint8_t buf1[64] = {};
	const vector4f vec_u = vector_set(0.25F, 0.5F, 0.75F, 0.125F);
	const vector4f vec_s = vector_set(-0.5F, 0.25F, 0.75F, 0.0F);
	const vector4f vec_f = vector_set(1.25F, -2.5F, 3.75F, -4.125F);

	ACL_IMPL_DEPRECATION_WARNING_PUSH
	pack_vector4_uXX_unsafe(vec_u, 11, buf0);
	CHECK(vector_all_near_equal(unpack_vector4_uXX_unsafe(11, buf0, 0), unpack_vector4_uXX_unsafe_be(11, buf0, 0), 1.0E-6F));

	pack_vector3_uXX_unsafe(vec_u, 11, buf0);
	CHECK(vector_all_near_equal3(unpack_vector3_uXX_unsafe(11, buf0, 0), unpack_vector3_uXX_unsafe_be(11, buf0, 0), 1.0E-6F));

	pack_vector3_sXX_unsafe(vec_s, 11, buf0);
	CHECK(vector_all_near_equal3(unpack_vector3_sXX_unsafe(11, buf0, 0), unpack_vector3_sXX_unsafe_be(11, buf0, 0), 1.0E-6F));

	pack_vector2_uXX_unsafe(vec_u, 11, buf0);
	CHECK(vector_all_near_equal2(unpack_vector2_uXX_unsafe(11, buf0, 0), unpack_vector2_uXX_unsafe_be(11, buf0, 0), 1.0E-6F));

	pack_vector4_128(vec_f, buf0);
	for (uint32_t i = 0U; i < 4U; ++i)
		unaligned_write(byte_swap(unaligned_load<uint32_t>(buf0 + i * 4U)), buf0 + i * 4U);

	memcpy_bits_be(buf1, 5, buf0, 0, 128);
	CHECK(vector_all_near_equal(unpack_vector4_128_unsafe(buf1, 5), unpack_vector4_128_unsafe_be(buf1, 5), 1.0E-6F));
	CHECK(vector_all_near_equal3(unpack_vector3_96_unsafe(buf1, 5), unpack_vector3_96_unsafe_be(buf1, 5), 1.0E-6F));
	CHECK(vector_all_near_equal2(unpack_vector2_64_unsafe(buf1, 5), unpack_vector2_64_unsafe_be(buf1, 5), 1.0E-6F));
	ACL_IMPL_DEPRECATION_WARNING_POP
}
