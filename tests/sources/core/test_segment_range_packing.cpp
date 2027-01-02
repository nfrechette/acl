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

#include "catch2.impl.h"

#include <acl/core/ansi_allocator.h>
#include <acl/core/compressed_tracks.h>
#include <acl/core/compressed_tracks_version.h>
#include <acl/core/hash.h>
#include <acl/core/impl/compressed_headers.h>
#include <acl/core/impl/debug_track_writer.h>
#include <acl/core/impl/segment_range_packing.h>
#include <acl/compression/compress.h>
#include <acl/compression/track_array.h>
#include <acl/decompression/decompress.h>

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>
#include <rtm/vqsf.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace acl;
using namespace acl::acl_impl;

namespace
{
	float next_float_up(float value)
	{
		return std::nextafter(value, 2.0F);
	}

	float next_float_down(float value)
	{
		return std::nextafter(value, -1.0F);
	}

	struct v23_transform_decompression_settings : public default_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_03_99_0; }
	};

	struct v22_transform_decompression_settings : public default_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
	};

	void copy_field_le_to_be(uint8_t* dst, const uint8_t* src, uint64_t bit_offset, uint32_t num_bits)
	{
		uint32_t value = 0U;
		memcpy_bits_le(&value, 0U, src, bit_offset, num_bits);
		uint32_t value_be = byte_swap(value << (32U - num_bits));
		memcpy_bits_be(dst, bit_offset, &value_be, 0U, num_bits);
	}

	// Converts a compressed multi-segment clip from v02_03_99_0 (9/7 scl_sq, LE) to v02_02_00 (8/8 linear, BE) in-place.
	// This lets us test legacy 8/8 segment range decoding on rotations, translations, and scales.
	void convert_clip_v23_to_v22_8_8(compressed_tracks* tracks)
	{
		uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
		tracks_header_v2_t v2_header = {};
		std::memcpy(&v2_header, raw_bytes + sizeof(raw_buffer_header), sizeof(v2_header));

		const track_type8 track_type = v2_header.get_track_type();
		const uint32_t num_tracks = v2_header.num_tracks;
		const uint32_t num_samples = v2_header.num_samples;
		const float sample_rate = float(v2_header.get_sample_rate());
		const bool is_uniform_scale = track_type == track_type8::vqsf;

		transform_tracks_header& transform_header = get_transform_tracks_header(*tracks);
		REQUIRE(transform_header.has_multiple_segments());

		const uint32_t num_rot = transform_header.num_animated_rotation_sub_tracks;
		const uint32_t num_rot_padded = align_to(num_rot, 4U);
		const uint32_t num_trans = transform_header.num_animated_translation_sub_tracks;
		const uint32_t num_scale = transform_header.num_animated_scale_sub_tracks;

		segment_header* segment_headers = transform_header.get_segment_headers();
		for (uint32_t seg_index = 0U; seg_index < transform_header.num_segments; ++seg_index)
		{
			uint8_t* format_per_track_data = nullptr;
			uint8_t* range_data = nullptr;
			uint8_t* animated_data = nullptr;
			transform_header.get_segment_data(v2_header, segment_headers[seg_index], format_per_track_data, range_data, animated_data);

			uint8_t* fmt_ptr = format_per_track_data;
			uint8_t* range_ptr = range_data;

			// Convert rotation groups (SoA: 24 bytes per 4 tracks)
			const uint32_t num_rot_groups = num_rot_padded / 4U;
			for (uint32_t group_index = 0U; group_index < num_rot_groups; ++group_index)
			{
				for (uint32_t lane = 0U; lane < 4U; ++lane)
				{
					const uint32_t bit_rate_bits = fmt_ptr[lane] & 0x1FU;
					if (bit_rate_bits == 0U)
						continue;	// Constant bit rate sample stays unchanged

					for (uint32_t comp = 0U; comp < 3U; ++comp)
					{
						const uint32_t lo_offset = comp * 4U + lane;
						const uint32_t hi_offset = (comp + 3U) * 4U + lane;
						const uint16_t packed = uint16_t(uint32_t(range_ptr[lo_offset]) | (uint32_t(range_ptr[hi_offset]) << 8U));

						float min_flt;
						float ext_flt;
						unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);

						range_ptr[lo_offset] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
						range_ptr[hi_offset] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
					}
				}

				fmt_ptr += 4U;
				range_ptr += 24U;
			}

			// Convert translations (AoS: 6 bytes per track)
			for (uint32_t track_index = 0U; track_index < num_trans; ++track_index)
			{
				const uint32_t bit_rate_bits = fmt_ptr[track_index];
				if (bit_rate_bits != 0U)
				{
					uint8_t min_u8[3];
					uint8_t ext_u8[3];
					for (uint32_t comp = 0U; comp < 3U; ++comp)
					{
						const uint16_t packed = unaligned_load<uint16_t>(range_ptr + comp * 2U);
						float min_flt;
						float ext_flt;
						unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
						min_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
						ext_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
					}
					std::memcpy(range_ptr + 0U, min_u8, 3U);
					std::memcpy(range_ptr + 3U, ext_u8, 3U);
				}

				range_ptr += 6U;
			}
			fmt_ptr += num_trans;

			// Convert scales (2 bytes per track for uniform scale, 6 bytes per track for non-uniform scale)
			for (uint32_t track_index = 0U; track_index < num_scale; ++track_index)
			{
				const uint32_t bit_rate_bits = fmt_ptr[track_index];
				if (is_uniform_scale)
				{
					if (bit_rate_bits != 0U)
					{
						const uint16_t packed = unaligned_load<uint16_t>(range_ptr);
						float min_flt;
						float ext_flt;
						unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
						range_ptr[0] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
						range_ptr[1] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
					}
					range_ptr += 2U;
				}
				else
				{
					if (bit_rate_bits != 0U)
					{
						uint8_t min_u8[3];
						uint8_t ext_u8[3];
						for (uint32_t comp = 0U; comp < 3U; ++comp)
						{
							const uint16_t packed = unaligned_load<uint16_t>(range_ptr + comp * 2U);
							float min_flt;
							float ext_flt;
							unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
							min_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
							ext_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
						}
						std::memcpy(range_ptr + 0U, min_u8, 3U);
						std::memcpy(range_ptr + 3U, ext_u8, 3U);
					}
					range_ptr += 6U;
				}
			}

			// Convert animated samples in this segment from little-endian to big-endian
			const uint32_t* seg_start_indices = transform_header.get_segment_start_indices();
			const uint32_t seg_num_samples = (seg_index + 1U < transform_header.num_segments)
				? (seg_start_indices[seg_index + 1U] - seg_start_indices[seg_index])
				: (num_samples - seg_start_indices[seg_index]);
			const uint32_t pose_bit_size = segment_headers[seg_index].animated_pose_bit_size;
			const uint32_t animated_byte_size = align_to(pose_bit_size * seg_num_samples, 8U) / 8U;
			if (animated_byte_size != 0U)
			{
				const uint32_t num_scale_components = is_uniform_scale ? 1U : 3U;
				std::vector<uint8_t> be_animated(animated_byte_size, 0U);
				uint64_t bit_offset = 0U;
				for (uint32_t sample_index = 0U; sample_index < seg_num_samples; ++sample_index)
				{
					const uint8_t* seg_fmt_ptr = format_per_track_data;
					for (uint32_t i = 0U; i < num_rot; ++i)
					{
						uint32_t bits = seg_fmt_ptr[i] & 0x1FU;
						if (bits == 31U)
							bits = 32U;
						if (bits != 0U)
						{
							for (uint32_t c = 0U; c < 3U; ++c)
							{
								copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, bits);
								bit_offset += bits;
							}
						}
					}
					seg_fmt_ptr += num_rot_padded;

					for (uint32_t i = 0U; i < num_trans; ++i)
					{
						uint32_t bits = seg_fmt_ptr[i];
						if (bits == 31U)
							bits = 32U;
						if (bits != 0U)
						{
							for (uint32_t c = 0U; c < 3U; ++c)
							{
								copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, bits);
								bit_offset += bits;
							}
						}
					}
					seg_fmt_ptr += num_trans;

					for (uint32_t i = 0U; i < num_scale; ++i)
					{
						uint32_t bits = seg_fmt_ptr[i];
						if (bits == 31U)
							bits = 32U;
						if (bits != 0U)
						{
							for (uint32_t c = 0U; c < num_scale_components; ++c)
							{
								copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, bits);
								bit_offset += bits;
							}
						}
					}
				}
				REQUIRE(bit_offset == uint64_t(pose_bit_size) * seg_num_samples);
				std::memcpy(animated_data, be_animated.data(), animated_byte_size);
			}
		}

		// Convert drop-component constant rotations from 8-wide SoA (v02_03_99_0) back to 4-wide SoA (v02_02_00)
		const uint32_t num_const_rot = transform_header.num_constant_rotation_samples;
		if (get_rotation_variant(v2_header.get_rotation_format()) != rotation_variant8::quat && num_const_rot != 0U)
		{
			uint8_t* constant_data = transform_header.get_constant_track_data();
			std::vector<uint32_t> raw_x(num_const_rot);
			std::vector<uint32_t> raw_y(num_const_rot);
			std::vector<uint32_t> raw_z(num_const_rot);

			for (uint32_t group_start = 0U; group_start < num_const_rot; group_start += 8U)
			{
				const uint32_t remaining = num_const_rot - group_start;
				const uint32_t group_size = remaining < 8U ? remaining : 8U;
				const uint8_t* group_ptr = constant_data + group_start * 3U * sizeof(uint32_t);
				for (uint32_t i = 0U; i < group_size; ++i)
				{
#if ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT == 1
					const uint32_t slot = (group_size == 8U) ? ((i >> 1U) | ((i & 1U) << 2U)) : i;
#else
					const uint32_t slot = i;
#endif
					std::memcpy(&raw_x[group_start + i], group_ptr + (slot + group_size * 0U) * sizeof(uint32_t), sizeof(uint32_t));
					std::memcpy(&raw_y[group_start + i], group_ptr + (slot + group_size * 1U) * sizeof(uint32_t), sizeof(uint32_t));
					std::memcpy(&raw_z[group_start + i], group_ptr + (slot + group_size * 2U) * sizeof(uint32_t), sizeof(uint32_t));
				}
			}

			for (uint32_t group_start = 0U; group_start < num_const_rot; group_start += 4U)
			{
				const uint32_t remaining = num_const_rot - group_start;
				const uint32_t group_size = remaining < 4U ? remaining : 4U;
				uint8_t* group_ptr = constant_data + group_start * 3U * sizeof(uint32_t);
				for (uint32_t i = 0U; i < group_size; ++i)
				{
					std::memcpy(group_ptr + (i + group_size * 0U) * sizeof(uint32_t), &raw_x[group_start + i], sizeof(uint32_t));
					std::memcpy(group_ptr + (i + group_size * 1U) * sizeof(uint32_t), &raw_y[group_start + i], sizeof(uint32_t));
					std::memcpy(group_ptr + (i + group_size * 2U) * sizeof(uint32_t), &raw_z[group_start + i], sizeof(uint32_t));
				}
			}
		}

		// Convert packed sub-track types from LSB-first (v02_03_99_0) to MSB-first (v02_02_00)
		const uint32_t num_sub_tracks_per_bone = v2_header.get_has_scale() ? 3U : 2U;
		const uint32_t num_sub_track_entries = ((num_tracks + k_num_sub_tracks_per_packed_entry - 1U) / k_num_sub_tracks_per_packed_entry) * num_sub_tracks_per_bone;
		packed_sub_track_types* sub_track_types = transform_header.get_sub_track_types();
		for (uint32_t entry_index = 0U; entry_index < num_sub_track_entries; ++entry_index)
			sub_track_types[entry_index].types = reverse_packed_sub_track_types(sub_track_types[entry_index].types);

		// Rewrite tracks_header in-place to the v02_02_00 layout and recompute the buffer hash
		tracks_header_v1_t v1_header = {};
		v1_header.tag = v2_header.tag;
		v1_header.version = compressed_tracks_version16::v02_02_00;
		v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
		v1_header.track_type = track_type;
		v1_header.num_tracks = num_tracks;
		v1_header.num_samples = num_samples;
		v1_header.sample_rate = sample_rate;
		v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
		std::memcpy(raw_bytes + sizeof(raw_buffer_header), &v1_header, sizeof(v1_header));

		raw_buffer_header* buf_header = reinterpret_cast<raw_buffer_header*>(raw_bytes);
		buf_header->hash = hash32(raw_bytes + sizeof(raw_buffer_header), buf_header->size - sizeof(raw_buffer_header));
	}
}

TEST_CASE("segment range 9/7 scl_sq exhaustive pack/unpack round-trip", "[core][segment_range]")
{
	uint32_t num_errors = 0U;

	for (uint32_t m = 0U; m <= 511U; ++m)
	{
		const float expected_min = float(m) * (1.0F / 511.0F);
		float prev_extent = -1.0F;

		for (uint32_t e = 0U; e <= 127U; ++e)
		{
			const uint16_t packed = uint16_t((m << 7U) | e);
			float decoded_min = -1.0F;
			float decoded_extent = -1.0F;
			unpack_segment_range_scalar_9_7(packed, decoded_min, decoded_extent);

			const float expected_extent = float((511U - m) * (e * e)) * (1.0F / (511.0F * 127.0F * 127.0F));
			if (decoded_min != expected_min || decoded_extent != expected_extent)
				num_errors++;

			if (decoded_extent < prev_extent)
				num_errors++;
			prev_extent = decoded_extent;

			if (m == 511U)
			{
				if (decoded_min != 1.0F || decoded_extent != 0.0F)
					num_errors++;
			}
			else
			{
				const uint16_t repacked = pack_segment_range_scalar_9_7(decoded_min, decoded_extent);
				if (repacked != packed)
					num_errors++;
			}
		}
	}

	// m == 511 always packs cleanly with e == 0
	CHECK(pack_segment_range_scalar_9_7(1.0F, 0.0F) == uint16_t(511U << 7U));
	CHECK(num_errors == 0U);
}

TEST_CASE("segment range 9/7 scl_sq quantization guarantees and edge cases", "[core][segment_range]")
{
	uint32_t num_errors = 0U;

	auto check_interval = [&](float rmin, float rmax)
	{
		float qmin = -1.0F;
		float qext = -1.0F;
		const uint16_t packed = quantize_segment_range_scalar_9_7(rmin, rmax, qmin, qext);

		float umin = -1.0F;
		float uext = -1.0F;
		unpack_segment_range_scalar_9_7(packed, umin, uext);

		const uint16_t repacked = pack_segment_range_scalar_9_7(qmin, qext);

		if (qmin > rmin || (qmin + qext) < rmax || qmin < 0.0F || qext < 0.0F)
			num_errors++;

		if (umin != qmin || uext != qext || repacked != packed)
			num_errors++;
	};

	// Explicit edge cases
	check_interval(0.0F, 0.0F);
	check_interval(1.0F, 1.0F);
	check_interval(0.0F, 1.0F);
	check_interval(0.0F, 1.0E-7F);
	check_interval(0.0F, 1.0E-30F);
	check_interval(0.5F, 0.5F);
	check_interval(0.999F, 1.0F);
	check_interval(0.916F, 1.0F);	// Near m == 468
	check_interval(0.948F, 1.0F);	// Near m == 484
	check_interval(0.979F, 1.0F);	// Near m == 500

	// Check specific edge values directly
	{
		float qmin;
		float qext;
		const uint16_t packed_zero = quantize_segment_range_scalar_9_7(0.0F, 0.0F, qmin, qext);
		CHECK(packed_zero == 0U);
		CHECK(qmin == 0.0F);
		CHECK(qext == 0.0F);

		const uint16_t packed_one = quantize_segment_range_scalar_9_7(1.0F, 1.0F, qmin, qext);
		CHECK(packed_one == uint16_t(511U << 7U));
		CHECK(qmin == 1.0F);
		CHECK(qext == 0.0F);

		const uint16_t packed_full = quantize_segment_range_scalar_9_7(0.0F, 1.0F, qmin, qext);
		CHECK(packed_full == 127U);
		CHECK(qmin == 0.0F);
		CHECK(qext == 1.0F);
	}

	// Sweep boundaries around every 9-bit min grid point
	for (uint32_t m = 0U; m <= 511U; ++m)
	{
		const float base = float(m) * (1.0F / 511.0F);
		const float candidates[3] = {
			base > 0.0F ? next_float_down(base) : 0.0F,
			base,
			base < 1.0F ? next_float_up(base) : 1.0F
		};

		for (uint32_t c = 0U; c < 3U; ++c)
		{
			const float rmin = candidates[c];
			check_interval(rmin, rmin);
			if (rmin < 1.0F)
			{
				check_interval(rmin, next_float_up(rmin));
				check_interval(rmin, 0.5F * (rmin + 1.0F));
				check_interval(rmin, 1.0F);
			}
		}
	}

	CHECK(num_errors == 0U);
}

TEST_CASE("segment range 9/7 scl_sq SIMD AoS and SoA unpack match scalar", "[core][segment_range]")
{
	// Include edge values: (0, 0), (0, 127), (511, 0), (510, 1), (468, 127), (484, 127), (500, 127), and varied mid-range pairs
	const uint16_t test_values[12] = {
		uint16_t((0U << 7U) | 0U),
		uint16_t((0U << 7U) | 127U),
		uint16_t((511U << 7U) | 0U),
		uint16_t((510U << 7U) | 1U),
		uint16_t((468U << 7U) | 127U),
		uint16_t((484U << 7U) | 127U),
		uint16_t((500U << 7U) | 127U),
		uint16_t((1U << 7U) | 1U),
		uint16_t((123U << 7U) | 45U),
		uint16_t((255U << 7U) | 64U),
		uint16_t((389U << 7U) | 126U),
		uint16_t((509U << 7U) | 17U),
	};

	// Test AoS vector3 unpack (4 triplets, unaligned buffer offset +1 with trailing padding)
	alignas(16) uint8_t aos_buffer[32] = {};
	for (uint32_t triplet = 0U; triplet < 4U; ++triplet)
	{
		uint8_t* ptr = &aos_buffer[1U];
		std::memcpy(ptr, &test_values[triplet * 3U], sizeof(uint16_t) * 3U);

		rtm::vector4f simd_min;
		rtm::vector4f simd_ext;
		unpack_segment_range_vector3_9_7_unsafe(ptr, simd_min, simd_ext);

		float min_arr[4];
		float ext_arr[4];
		rtm::vector_store(simd_min, min_arr);
		rtm::vector_store(simd_ext, ext_arr);

		for (uint32_t comp = 0U; comp < 3U; ++comp)
		{
			float ref_min;
			float ref_ext;
			unpack_segment_range_scalar_9_7(test_values[triplet * 3U + comp], ref_min, ref_ext);
			CHECK(min_arr[comp] == ref_min);
			CHECK(ext_arr[comp] == ref_ext);
		}
	}

	// Test rotation SoA group unpack (4 bones x 3 components = 24 bytes, unaligned offset +1 with trailing padding)
	alignas(16) uint8_t soa_buffer[48] = {};
	uint8_t* soa_ptr = &soa_buffer[1U];
	for (uint32_t bone = 0U; bone < 4U; ++bone)
	{
		const uint16_t px = test_values[bone * 3U + 0U];
		const uint16_t py = test_values[bone * 3U + 1U];
		const uint16_t pz = test_values[bone * 3U + 2U];

		soa_ptr[bone + 0U] = uint8_t(px & 0xFFU);
		soa_ptr[bone + 4U] = uint8_t(py & 0xFFU);
		soa_ptr[bone + 8U] = uint8_t(pz & 0xFFU);
		soa_ptr[bone + 12U] = uint8_t(px >> 8U);
		soa_ptr[bone + 16U] = uint8_t(py >> 8U);
		soa_ptr[bone + 20U] = uint8_t(pz >> 8U);
	}

	rtm::vector4f min_xxxx;
	rtm::vector4f min_yyyy;
	rtm::vector4f min_zzzz;
	rtm::vector4f ext_xxxx;
	rtm::vector4f ext_yyyy;
	rtm::vector4f ext_zzzz;
	unpack_segment_range_group_9_7(soa_ptr, min_xxxx, min_yyyy, min_zzzz, ext_xxxx, ext_yyyy, ext_zzzz);

	float min_x[4];
	float min_y[4];
	float min_z[4];
	float ext_x[4];
	float ext_y[4];
	float ext_z[4];
	rtm::vector_store(min_xxxx, min_x);
	rtm::vector_store(min_yyyy, min_y);
	rtm::vector_store(min_zzzz, min_z);
	rtm::vector_store(ext_xxxx, ext_x);
	rtm::vector_store(ext_yyyy, ext_y);
	rtm::vector_store(ext_zzzz, ext_z);

	for (uint32_t bone = 0U; bone < 4U; ++bone)
	{
		float ref_min_x, ref_ext_x;
		float ref_min_y, ref_ext_y;
		float ref_min_z, ref_ext_z;
		unpack_segment_range_scalar_9_7(test_values[bone * 3U + 0U], ref_min_x, ref_ext_x);
		unpack_segment_range_scalar_9_7(test_values[bone * 3U + 1U], ref_min_y, ref_ext_y);
		unpack_segment_range_scalar_9_7(test_values[bone * 3U + 2U], ref_min_z, ref_ext_z);

		CHECK(min_x[bone] == ref_min_x);
		CHECK(min_y[bone] == ref_min_y);
		CHECK(min_z[bone] == ref_min_z);
		CHECK(ext_x[bone] == ref_ext_x);
		CHECK(ext_y[bone] == ref_ext_y);
		CHECK(ext_z[bone] == ref_ext_z);

		rtm::vector4f single_min;
		rtm::vector4f single_ext;
		unpack_segment_range_single_rotation_9_7(soa_ptr, bone, single_min, single_ext);
		CHECK(rtm::vector_get_x(single_min) == ref_min_x);
		CHECK(rtm::vector_get_y(single_min) == ref_min_y);
		CHECK(rtm::vector_get_z(single_min) == ref_min_z);
		CHECK(rtm::vector_get_x(single_ext) == ref_ext_x);
		CHECK(rtm::vector_get_y(single_ext) == ref_ext_y);
		CHECK(rtm::vector_get_z(single_ext) == ref_ext_z);
	}
}

TEST_CASE("segment range 9/7 scl_sq and legacy 8/8 versioned decompression round-trip", "[compression][decompression][segment_range]")
{
	ansi_allocator allocator;

	const uint32_t num_tracks = 5U;		// 1 full rotation group of 4 + 1 partial group of 1
	const uint32_t num_samples = 48U;	// Forces multiple segments
	const float sample_rate = 30.0F;

	// Test both vqvf (non-uniform scale) and vqsf (uniform scale)
	{
		track_array_vqvf raw_tracks(allocator, num_tracks);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, num_samples, sample_rate);
			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
			{
				const float phase = float(sample_index) * 0.15F + float(track_index) * 0.7F;
				// Track 2 has a constant segment in the middle to exercise mixed constant/variable groups
				const float rot_angle = (track_index == 2U && sample_index >= 16U && sample_index < 32U) ? 0.5F : (0.5F + 0.4F * std::sin(phase));
				const rtm::quatf rot = rtm::quat_from_euler(rot_angle, 0.3F * std::cos(phase * 0.7F), 0.2F * std::sin(phase * 1.3F));
				const rtm::vector4f trans = rtm::vector_set(
					std::sin(phase) * 5.0F + float(track_index),
					std::cos(phase * 0.5F) * 3.0F,
					float(sample_index) * 0.1F);
				const rtm::vector4f scale = rtm::vector_set(
					1.0F + 0.25F * std::sin(phase),
					1.0F + 0.15F * std::cos(phase * 0.8F),
					1.0F + 0.10F * std::sin(phase * 1.2F));
				track_[sample_index] = rtm::vqv_set(rot, trans, scale);
			}
			raw_tracks[track_index] = std::move(track_);
		}

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);
		REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_03_99_0);
		REQUIRE(get_transform_tracks_header(*tracks).has_multiple_segments());

		// Verify v02_03_99_0 decompression with both version::any and single-version settings (grouped and single-track)
		decompression_context<default_transform_decompression_settings> any_ctx;
		decompression_context<v23_transform_decompression_settings> v23_ctx;
		REQUIRE(any_ctx.initialize(*tracks));
		REQUIRE(v23_ctx.initialize(*tracks));

		debug_track_writer writer_any(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer writer_v23(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer writer_single(allocator, track_type8::vqvf, num_tracks);

		for (uint32_t sample_index = 0U; sample_index < num_samples; sample_index += 5U)
		{
			const double sample_time = double(sample_index) / double(sample_rate);
			any_ctx.seek(sample_time, sample_rounding_policy::none);
			any_ctx.decompress_tracks(writer_any);
			v23_ctx.seek(sample_time, sample_rounding_policy::none);
			v23_ctx.decompress_tracks(writer_v23);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				v23_ctx.decompress_track(track_index, writer_single);

				const rtm::vqvf expected = raw_tracks[track_index][sample_index];
				const rtm::vqvf got_any = writer_any.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_v23 = writer_v23.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_single = writer_single.get_vqvf_tracks()[track_index];

				CHECK(rtm::quat_near_equal(rtm::quat_ensure_positive_w(got_any.rotation), rtm::quat_ensure_positive_w(expected.rotation), 0.002F));
				CHECK(rtm::vector_all_near_equal3(got_any.translation, expected.translation, 0.002F));
				CHECK(rtm::vector_all_near_equal3(got_any.scale, expected.scale, 0.002F));

				CHECK(rtm::quat_near_equal(got_any.rotation, got_v23.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_any.translation, got_v23.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_any.scale, got_v23.scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(got_v23.rotation, got_single.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_v23.translation, got_single.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_v23.scale, got_single.scale, 1.0E-5F));
			}
		}

		// Convert to legacy v02_02_00 (8/8 linear) and verify both version::any and v22-only settings decode accurately
		convert_clip_v23_to_v22_8_8(tracks);
		REQUIRE(tracks->is_valid(true).empty());
		REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_02_00);

		decompression_context<default_transform_decompression_settings> legacy_any_ctx;
		decompression_context<v22_transform_decompression_settings> legacy_v22_ctx;
		REQUIRE(legacy_any_ctx.initialize(*tracks));
		REQUIRE(legacy_v22_ctx.initialize(*tracks));

		debug_track_writer legacy_writer_any(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer legacy_writer_v22(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer legacy_writer_single(allocator, track_type8::vqvf, num_tracks);

		for (uint32_t sample_index = 0U; sample_index < num_samples; sample_index += 7U)
		{
			const double sample_time = double(sample_index) / double(sample_rate);
			legacy_any_ctx.seek(sample_time, sample_rounding_policy::none);
			legacy_any_ctx.decompress_tracks(legacy_writer_any);
			legacy_v22_ctx.seek(sample_time, sample_rounding_policy::none);
			legacy_v22_ctx.decompress_tracks(legacy_writer_v22);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				legacy_v22_ctx.decompress_track(track_index, legacy_writer_single);

				const rtm::vqvf expected = raw_tracks[track_index][sample_index];
				const rtm::vqvf got_any = legacy_writer_any.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_v22 = legacy_writer_v22.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_single = legacy_writer_single.get_vqvf_tracks()[track_index];

				// Re-quantizing segment ranges to 8-bit introduces at most ~1/510 of the clip range
				CHECK(rtm::quat_near_equal(rtm::quat_ensure_positive_w(got_any.rotation), rtm::quat_ensure_positive_w(expected.rotation), 0.02F));
				CHECK(rtm::vector_all_near_equal3(got_any.translation, expected.translation, 0.05F));
				CHECK(rtm::vector_all_near_equal3(got_any.scale, expected.scale, 0.02F));

				CHECK(rtm::quat_near_equal(got_any.rotation, got_v22.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_any.translation, got_v22.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_any.scale, got_v22.scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(got_v22.rotation, got_single.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_v22.translation, got_single.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(got_v22.scale, got_single.scale, 1.0E-5F));
			}
		}

		allocator.deallocate(tracks, tracks->get_size());
	}

	// Uniform scale (vqsf) round-trip and v02_02_00 legacy compatibility
	{
		track_array_vqsf raw_tracks(allocator, num_tracks);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			track_vqsf track_ = track_vqsf::make_reserve(desc, allocator, num_samples, sample_rate);
			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
			{
				const float phase = float(sample_index) * 0.15F + float(track_index) * 0.5F;
				const rtm::quatf rot = rtm::quat_from_euler(0.4F * std::sin(phase), 0.3F * std::cos(phase), 0.1F);
				const rtm::vector4f trans = rtm::vector_set(std::sin(phase) * 2.0F, std::cos(phase) * 2.0F, float(sample_index) * 0.05F);
				const float scale = 1.0F + 0.3F * std::sin(phase * 1.1F);
				track_[sample_index] = rtm::vqs_set(rot, trans, scale);
			}
			raw_tracks[track_index] = std::move(track_);
		}

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);
		REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_03_99_0);
		REQUIRE(get_transform_tracks_header(*tracks).has_multiple_segments());

		decompression_context<v23_transform_decompression_settings> v23_ctx;
		REQUIRE(v23_ctx.initialize(*tracks));

		debug_track_writer writer_v23(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer writer_single(allocator, track_type8::vqvf, num_tracks);

		for (uint32_t sample_index = 0U; sample_index < num_samples; sample_index += 7U)
		{
			const double sample_time = double(sample_index) / double(sample_rate);
			v23_ctx.seek(sample_time, sample_rounding_policy::none);
			v23_ctx.decompress_tracks(writer_v23);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				v23_ctx.decompress_track(track_index, writer_single);
				const float expected_scale = rtm::vqs_get_scale(raw_tracks[track_index][sample_index]);
				const float got_scale = rtm::vector_get_x(writer_v23.get_vqvf_tracks()[track_index].scale);
				const float got_single = rtm::vector_get_x(writer_single.get_vqvf_tracks()[track_index].scale);
				CHECK(rtm::scalar_near_equal(got_scale, expected_scale, 0.002F));
				CHECK(rtm::scalar_near_equal(got_scale, got_single, 1.0E-5F));
			}
		}

		convert_clip_v23_to_v22_8_8(tracks);
		REQUIRE(tracks->is_valid(true).empty());

		decompression_context<v22_transform_decompression_settings> v22_ctx;
		REQUIRE(v22_ctx.initialize(*tracks));

		debug_track_writer legacy_writer_v22(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer legacy_writer_single(allocator, track_type8::vqvf, num_tracks);

		for (uint32_t sample_index = 0U; sample_index < num_samples; sample_index += 7U)
		{
			const double sample_time = double(sample_index) / double(sample_rate);
			v22_ctx.seek(sample_time, sample_rounding_policy::none);
			v22_ctx.decompress_tracks(legacy_writer_v22);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				v22_ctx.decompress_track(track_index, legacy_writer_single);
				const float expected_scale = rtm::vqs_get_scale(raw_tracks[track_index][sample_index]);
				const float got_scale = rtm::vector_get_x(legacy_writer_v22.get_vqvf_tracks()[track_index].scale);
				const float got_single = rtm::vector_get_x(legacy_writer_single.get_vqvf_tracks()[track_index].scale);
				CHECK(rtm::scalar_near_equal(got_scale, expected_scale, 0.02F));
				CHECK(rtm::scalar_near_equal(got_scale, got_single, 1.0E-5F));
			}
		}

		allocator.deallocate(tracks, tracks->get_size());
	}
}
