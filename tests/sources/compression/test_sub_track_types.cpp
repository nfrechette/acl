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

#include <acl/compression/compress.h>
#include <acl/compression/track_array.h>
#include <acl/core/ansi_allocator.h>
#include <acl/core/compressed_tracks_version.h>
#include <acl/core/hash.h>
#include <acl/core/track_writer.h>
#include <acl/core/impl/compressed_headers.h>
#include <acl/decompression/decompress.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqsf.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

using namespace acl;

namespace
{
	struct counting_track_writer_t : public track_writer
	{
		std::vector<uint32_t> rotation_writes;
		std::vector<uint32_t> translation_writes;
		std::vector<uint32_t> scale_writes;
		std::vector<uint32_t> variable_default_rotation_calls;
		std::vector<uint32_t> variable_default_translation_calls;
		std::vector<uint32_t> variable_default_scale_calls;
		std::vector<rtm::vqvf> output;
		uint32_t out_of_range_writes = 0U;

		explicit counting_track_writer_t(uint32_t num_tracks)
			: rotation_writes(num_tracks, 0U)
			, translation_writes(num_tracks, 0U)
			, scale_writes(num_tracks, 0U)
			, variable_default_rotation_calls(num_tracks, 0U)
			, variable_default_translation_calls(num_tracks, 0U)
			, variable_default_scale_calls(num_tracks, 0U)
			, output(num_tracks, rtm::vqv_identity())
		{}

		static constexpr default_sub_track_mode get_default_rotation_mode() { return default_sub_track_mode::variable; }
		static constexpr default_sub_track_mode get_default_translation_mode() { return default_sub_track_mode::variable; }
		static constexpr default_sub_track_mode get_default_scale_mode() { return default_sub_track_mode::variable; }

		rtm::quatf RTM_SIMD_CALL get_variable_default_rotation(uint32_t track_index)
		{
			if (track_index < variable_default_rotation_calls.size())
				variable_default_rotation_calls[track_index]++;
			else
				out_of_range_writes++;
			return rtm::quat_identity();
		}

		rtm::vector4f RTM_SIMD_CALL get_variable_default_translation(uint32_t track_index)
		{
			if (track_index < variable_default_translation_calls.size())
				variable_default_translation_calls[track_index]++;
			else
				out_of_range_writes++;
			return rtm::vector_zero();
		}

		rtm::vector4f RTM_SIMD_CALL get_variable_default_scale(uint32_t track_index)
		{
			if (track_index < variable_default_scale_calls.size())
				variable_default_scale_calls[track_index]++;
			else
				out_of_range_writes++;
			return rtm::vector_set(1.0F);
		}

		void RTM_SIMD_CALL write_rotation(uint32_t track_index, rtm::quatf_arg0 rotation)
		{
			if (track_index < rotation_writes.size())
			{
				rotation_writes[track_index]++;
				output[track_index].rotation = rotation;
			}
			else
			{
				out_of_range_writes++;
			}
		}

		void RTM_SIMD_CALL write_translation(uint32_t track_index, rtm::vector4f_arg0 translation)
		{
			if (track_index < translation_writes.size())
			{
				translation_writes[track_index]++;
				output[track_index].translation = translation;
			}
			else
			{
				out_of_range_writes++;
			}
		}

		void RTM_SIMD_CALL write_scale(uint32_t track_index, rtm::vector4f_arg0 scale)
		{
			if (track_index < scale_writes.size())
			{
				scale_writes[track_index]++;
				output[track_index].scale = scale;
			}
			else
			{
				out_of_range_writes++;
			}
		}
	};

	struct v23_transform_settings_t : public default_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_03_99_0; }
	};

	struct v22_transform_settings_t : public default_transform_decompression_settings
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

	// Converts a single-segment v02_03_99_0 transform clip to v02_02_00 in-place
	// (header + MSB-first sub-track types + big-endian animated samples).
	void convert_single_segment_clip_v23_to_v22(compressed_tracks* tracks)
	{
		uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
		acl_impl::tracks_header_v2_t v2_header = {};
		std::memcpy(&v2_header, raw_bytes + sizeof(acl_impl::raw_buffer_header), sizeof(v2_header));

		acl_impl::transform_tracks_header& transform_header = acl_impl::get_transform_tracks_header(*tracks);
		REQUIRE(!transform_header.has_multiple_segments());

		// Convert animated samples from little-endian to big-endian
		const uint32_t num_rot = transform_header.num_animated_rotation_sub_tracks;
		const uint32_t num_rot_padded = align_to(num_rot, 4U);
		const uint32_t num_trans = transform_header.num_animated_translation_sub_tracks;
		const uint32_t num_scale = transform_header.num_animated_scale_sub_tracks;
		const uint32_t num_scale_components = (v2_header.get_track_type() == track_type8::vqsf) ? 1U : 3U;

		acl_impl::segment_header& seg = transform_header.get_segment_headers()[0];
		uint8_t* format_per_track_data = nullptr;
		uint8_t* range_data = nullptr;
		uint8_t* animated_data = nullptr;
		transform_header.get_segment_data(v2_header, seg, format_per_track_data, range_data, animated_data);

		const uint32_t pose_bit_size = seg.animated_pose_bit_size;
		const uint32_t seg_num_samples = v2_header.num_samples;
		const uint32_t animated_byte_size = align_to(pose_bit_size * seg_num_samples, 8U) / 8U;
		if (animated_byte_size != 0U)
		{
			std::vector<uint8_t> be_animated(animated_byte_size, 0U);
			uint64_t bit_offset = 0U;
			for (uint32_t sample_index = 0U; sample_index < seg_num_samples; ++sample_index)
			{
				const uint8_t* fmt_ptr = format_per_track_data;
				for (uint32_t i = 0U; i < num_rot; ++i)
				{
					uint32_t bits = fmt_ptr[i] & 0x1FU;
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
				fmt_ptr += num_rot_padded;

				for (uint32_t i = 0U; i < num_trans; ++i)
				{
					uint32_t bits = fmt_ptr[i];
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
				fmt_ptr += num_trans;

				for (uint32_t i = 0U; i < num_scale; ++i)
				{
					uint32_t bits = fmt_ptr[i];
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

		const uint32_t num_tracks = v2_header.num_tracks;
		const uint32_t num_sub_tracks_per_bone = v2_header.get_has_scale() ? 3U : 2U;
		const uint32_t num_sub_track_entries = ((num_tracks + acl_impl::k_num_sub_tracks_per_packed_entry - 1U) / acl_impl::k_num_sub_tracks_per_packed_entry) * num_sub_tracks_per_bone;
		acl_impl::packed_sub_track_types* sub_track_types = transform_header.get_sub_track_types();
		for (uint32_t entry_index = 0U; entry_index < num_sub_track_entries; ++entry_index)
			sub_track_types[entry_index].types = acl_impl::reverse_packed_sub_track_types(sub_track_types[entry_index].types);

		acl_impl::tracks_header_v1_t v1_header = {};
		v1_header.tag = v2_header.tag;
		v1_header.version = compressed_tracks_version16::v02_02_00;
		v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
		v1_header.track_type = v2_header.get_track_type();
		v1_header.num_tracks = num_tracks;
		v1_header.num_samples = v2_header.num_samples;
		v1_header.sample_rate = float(v2_header.get_sample_rate());
		v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
		std::memcpy(raw_bytes + sizeof(acl_impl::raw_buffer_header), &v1_header, sizeof(v1_header));

		acl_impl::raw_buffer_header* buf_header = reinterpret_cast<acl_impl::raw_buffer_header*>(raw_bytes);
		buf_header->hash = hash32(raw_bytes + sizeof(acl_impl::raw_buffer_header), buf_header->size - sizeof(acl_impl::raw_buffer_header));
	}
}

TEST_CASE("default sub-track padding mask does not write constant tracks", "[compression][decompression][sub_track_types]")
{
	ansi_allocator allocator;

	const uint32_t k_num_samples = 16U;
	const double k_sample_rate = 30.0;
	const uint32_t track_counts[] = { 1U, 3U, 15U, 16U, 17U, 32U, 33U };

	const rtm::quatf k_const_rotation = rtm::quat_normalize(rtm::quat_from_euler(0.5F, 0.3F, 0.2F));
	const rtm::vector4f k_const_translation = rtm::vector_set(1.5F, -2.25F, 3.75F);
	const rtm::vector4f k_const_scale = rtm::vector_set(2.0F, 1.5F, 0.75F);

	for (uint32_t num_tracks : track_counts)
	{
		track_array_vqvf raw_tracks(allocator, num_tracks);
		std::vector<bool> is_rot_default(num_tracks, false);
		std::vector<bool> is_trans_default(num_tracks, false);
		std::vector<bool> is_scale_default(num_tracks, false);

		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			// Mix constant, default, and animated sub-tracks so the last 16-track word always has constant tracks.
			// For num_tracks == 1, all three sub-tracks are constant.
			const uint32_t pattern = track_index % 3U;
			is_rot_default[track_index] = (pattern == 1U);
			is_trans_default[track_index] = (pattern == 2U);
			is_scale_default[track_index] = (pattern == 1U);

			track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0U; sample_index < k_num_samples; ++sample_index)
			{
				const float phase = float(sample_index) * 0.2F + float(track_index) * 0.3F;

				rtm::quatf rot = rtm::quat_identity();
				if (pattern == 0U)
					rot = k_const_rotation;
				else if (pattern == 2U)
					rot = rtm::quat_from_euler(0.4F * std::sin(phase), 0.3F * std::cos(phase), 0.1F);

				rtm::vector4f trans = rtm::vector_zero();
				if (pattern == 0U)
					trans = k_const_translation;
				else if (pattern == 1U)
					trans = rtm::vector_set(std::sin(phase) * 2.0F, std::cos(phase), float(sample_index) * 0.25F);

				rtm::vector4f scale = rtm::vector_set(1.0F);
				if (pattern == 0U)
					scale = k_const_scale;
				else if (pattern == 2U)
					scale = rtm::vector_set(1.0F + 0.3F * std::sin(phase), 1.0F + 0.2F * std::cos(phase), 1.0F + 0.1F * std::sin(phase));

				track_[sample_index] = rtm::vqv_set(rot, trans, scale);
			}

			raw_tracks[track_index] = std::move(track_);
		}

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);

		decompression_context<default_transform_decompression_settings> context;
		REQUIRE(context.initialize(*tracks));
		context.seek(0.0, sample_rounding_policy::none);

		counting_track_writer_t writer(num_tracks);
		context.decompress_tracks(writer);

		CHECK(writer.out_of_range_writes == 0U);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			INFO("num_tracks=" << num_tracks << " track_index=" << track_index);
			CHECK(writer.rotation_writes[track_index] == 1U);
			CHECK(writer.translation_writes[track_index] == 1U);
			CHECK(writer.scale_writes[track_index] == 1U);

			CHECK(writer.variable_default_rotation_calls[track_index] == (is_rot_default[track_index] ? 1U : 0U));
			CHECK(writer.variable_default_translation_calls[track_index] == (is_trans_default[track_index] ? 1U : 0U));
			CHECK(writer.variable_default_scale_calls[track_index] == (is_scale_default[track_index] ? 1U : 0U));

			const rtm::vqvf expected = raw_tracks[track_index][0U];
			CHECK(rtm::quat_near_equal(rtm::quat_ensure_positive_w(writer.output[track_index].rotation), rtm::quat_ensure_positive_w(expected.rotation), 0.002F));
			CHECK(rtm::vector_all_near_equal3(writer.output[track_index].translation, expected.translation, 0.002F));
			CHECK(rtm::vector_all_near_equal3(writer.output[track_index].scale, expected.scale, 0.002F));
		}

		allocator.deallocate(tracks, tracks->get_size());
	}

	// Also cover high-density default words (>= 13 default tracks) with constant tracks in the same last entry
	const uint32_t high_density_counts[] = { 15U, 16U, 31U, 32U };
	for (uint32_t num_tracks : high_density_counts)
	{
		track_array_vqvf raw_tracks(allocator, num_tracks);
		const uint32_t last_word_start = ((num_tracks - 1U) / 16U) * 16U;

		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			// Make the last track in the final word constant and every other track in that word default
			const bool is_constant = (track_index == num_tracks - 1U) || (track_index < last_word_start && (track_index % 4U) == 0U);

			track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0U; sample_index < k_num_samples; ++sample_index)
			{
				if (is_constant)
					track_[sample_index] = rtm::vqv_set(k_const_rotation, k_const_translation, k_const_scale);
				else
					track_[sample_index] = rtm::vqv_identity();
			}

			raw_tracks[track_index] = std::move(track_);
		}

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);

		decompression_context<default_transform_decompression_settings> context;
		REQUIRE(context.initialize(*tracks));
		context.seek(0.0, sample_rounding_policy::none);

		counting_track_writer_t writer(num_tracks);
		context.decompress_tracks(writer);

		CHECK(writer.out_of_range_writes == 0U);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			const bool is_constant = (track_index == num_tracks - 1U) || (track_index < last_word_start && (track_index % 4U) == 0U);
			INFO("high_density num_tracks=" << num_tracks << " track_index=" << track_index);
			CHECK(writer.rotation_writes[track_index] == 1U);
			CHECK(writer.translation_writes[track_index] == 1U);
			CHECK(writer.scale_writes[track_index] == 1U);

			CHECK(writer.variable_default_rotation_calls[track_index] == (is_constant ? 0U : 1U));
			CHECK(writer.variable_default_translation_calls[track_index] == (is_constant ? 0U : 1U));
			CHECK(writer.variable_default_scale_calls[track_index] == (is_constant ? 0U : 1U));

			const rtm::vqvf expected = raw_tracks[track_index][0U];
			CHECK(rtm::quat_near_equal(rtm::quat_ensure_positive_w(writer.output[track_index].rotation), rtm::quat_ensure_positive_w(expected.rotation), 0.002F));
			CHECK(rtm::vector_all_near_equal3(writer.output[track_index].translation, expected.translation, 0.002F));
			CHECK(rtm::vector_all_near_equal3(writer.output[track_index].scale, expected.scale, 0.002F));
		}

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("reverse_packed_sub_track_types reverses 2-bit slots", "[core][sub_track_types]")
{
	CHECK(acl_impl::reverse_packed_sub_track_types(0x00000000U) == 0x00000000U);
	CHECK(acl_impl::reverse_packed_sub_track_types(0x55555555U) == 0x55555555U);
	CHECK(acl_impl::reverse_packed_sub_track_types(0xAAAAAAAAU) == 0xAAAAAAAAU);
	CHECK(acl_impl::reverse_packed_sub_track_types(0xFFFFFFFFU) == 0xFFFFFFFFU);

	// Verify each individual 2-bit slot i maps to slot (15 - i) with its 2-bit value preserved
	for (uint32_t slot = 0U; slot < 16U; ++slot)
	{
		for (uint32_t value = 1U; value <= 3U; ++value)
		{
			const uint32_t lsb_word = value << (slot * 2U);
			const uint32_t msb_word = value << ((15U - slot) * 2U);
			CHECK(acl_impl::reverse_packed_sub_track_types(lsb_word) == msb_word);
			CHECK(acl_impl::reverse_packed_sub_track_types(msb_word) == lsb_word);
		}
	}

	// Verify a mixed pattern with all 16 slots populated
	uint32_t lsb_mixed = 0U;
	uint32_t msb_mixed = 0U;
	for (uint32_t slot = 0U; slot < 16U; ++slot)
	{
		const uint32_t value = slot % 3U;
		lsb_mixed |= value << (slot * 2U);
		msb_mixed |= value << ((15U - slot) * 2U);
	}
	CHECK(acl_impl::reverse_packed_sub_track_types(lsb_mixed) == msb_mixed);
	CHECK(acl_impl::reverse_packed_sub_track_types(msb_mixed) == lsb_mixed);
}

TEST_CASE("packed sub-track types use LSB-first layout and preserve legacy MSB-first decompression", "[compression][decompression][sub_track_types]")
{
	ansi_allocator allocator;

	const uint32_t k_num_samples = 16U;
	const double k_sample_rate = 30.0;
	const uint32_t track_counts[] = { 1U, 3U, 15U, 16U, 17U, 31U, 32U, 33U };

	const rtm::vector4f k_const_translation = rtm::vector_set(1.5F, -2.25F, 3.75F);
	const rtm::vector4f k_const_scale = rtm::vector_set(2.0F, 1.5F, 0.75F);

	// Test low-density mixed entries and high-density constant/animated/default entries
	for (uint32_t mode = 0U; mode < 4U; ++mode)
	{
		for (uint32_t num_tracks : track_counts)
		{
			track_array_vqvf raw_tracks(allocator, num_tracks);
			std::vector<uint32_t> expected_rot_type(num_tracks, 0U);
			std::vector<uint32_t> expected_trans_type(num_tracks, 0U);
			std::vector<uint32_t> expected_scale_type(num_tracks, 0U);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				track_desc_transformf desc;
				desc.output_index = track_index;
				desc.precision = 0.0001F;
				desc.shell_distance = 1.0F;

				uint32_t rot_type = 0U;
				uint32_t trans_type = 0U;
				uint32_t scale_type = 0U;

				if (mode == 0U)
				{
					// Low-density mix of all three sub-track types
					rot_type = track_index % 3U;
					trans_type = (track_index + 1U) % 3U;
					scale_type = (track_index + 2U) % 3U;
				}
				else if (mode == 1U)
				{
					// High-density default (>= 13 per full word)
					rot_type = (track_index % 16U == 15U) ? 1U : 0U;
					trans_type = (track_index % 16U == 0U) ? 2U : 0U;
					scale_type = (track_index % 16U == 7U) ? 1U : 0U;
				}
				else if (mode == 2U)
				{
					// High-density constant (>= 13 per full word)
					rot_type = (track_index % 16U == 14U) ? 0U : 1U;
					trans_type = (track_index % 16U == 1U) ? 2U : 1U;
					scale_type = (track_index % 16U == 15U) ? 0U : 1U;
				}
				else
				{
					// High-density animated (>= 13 per full word)
					rot_type = (track_index % 16U == 0U) ? 1U : 2U;
					trans_type = (track_index % 16U == 15U) ? 0U : 2U;
					scale_type = (track_index % 16U == 2U) ? 1U : 2U;
				}

				expected_rot_type[track_index] = rot_type;
				expected_trans_type[track_index] = trans_type;
				expected_scale_type[track_index] = scale_type;

				track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
				for (uint32_t sample_index = 0U; sample_index < k_num_samples; ++sample_index)
				{
					const float phase = float(sample_index) * 0.2F + float(track_index) * 0.3F;

					rtm::quatf rot = rtm::quat_identity();
					if (rot_type == 1U)
						rot = rtm::quat_normalize(rtm::quat_from_euler(0.4F + float(track_index) * 0.01F, 0.3F, 0.2F));
					else if (rot_type == 2U)
						rot = rtm::quat_from_euler(0.4F * std::sin(phase), 0.3F * std::cos(phase), 0.1F);

					rtm::vector4f trans = rtm::vector_zero();
					if (trans_type == 1U)
						trans = rtm::vector_add(k_const_translation, rtm::vector_set(float(track_index) * 0.1F));
					else if (trans_type == 2U)
						trans = rtm::vector_set(std::sin(phase) * 2.0F, std::cos(phase), float(sample_index) * 0.25F);

					rtm::vector4f scale = rtm::vector_set(1.0F);
					if (scale_type == 1U)
						scale = rtm::vector_add(k_const_scale, rtm::vector_set(float(track_index) * 0.05F));
					else if (scale_type == 2U)
						scale = rtm::vector_set(1.0F + 0.3F * std::sin(phase), 1.0F + 0.2F * std::cos(phase), 1.0F + 0.1F * std::sin(phase));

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

			// Verify raw packed sub-track types use LSB-first layout with zeroed unused MSB slots
			const acl_impl::transform_tracks_header& transform_header = acl_impl::get_transform_tracks_header(*tracks);
			const uint32_t num_entries_per_type = (num_tracks + acl_impl::k_num_sub_tracks_per_packed_entry - 1U) / acl_impl::k_num_sub_tracks_per_packed_entry;
			const acl_impl::packed_sub_track_types* rot_entries = transform_header.get_sub_track_types();
			const acl_impl::packed_sub_track_types* trans_entries = rot_entries + num_entries_per_type;
			const acl_impl::packed_sub_track_types* scale_entries = trans_entries + num_entries_per_type;
			const bool has_scale = acl_impl::get_tracks_header(*tracks).get_has_scale();

			for (uint32_t entry_index = 0U; entry_index < num_entries_per_type; ++entry_index)
			{
				uint32_t expected_rot_word = 0U;
				uint32_t expected_trans_word = 0U;
				uint32_t expected_scale_word = 0U;

				for (uint32_t slot = 0U; slot < 16U; ++slot)
				{
					const uint32_t track_index = entry_index * 16U + slot;
					if (track_index >= num_tracks)
						break;

					expected_rot_word |= expected_rot_type[track_index] << (slot * 2U);
					expected_trans_word |= expected_trans_type[track_index] << (slot * 2U);
					expected_scale_word |= expected_scale_type[track_index] << (slot * 2U);
				}

				CHECK(rot_entries[entry_index].types == expected_rot_word);
				CHECK(trans_entries[entry_index].types == expected_trans_word);
				if (has_scale)
					CHECK(scale_entries[entry_index].types == expected_scale_word);
			}

			// Verify v02_03_99_0 decompression (version::any and v23-only, full pose and single track)
			const double sample_time = 5.0 / k_sample_rate;
			decompression_context<default_transform_decompression_settings> any_ctx;
			decompression_context<v23_transform_settings_t> v23_ctx;
			REQUIRE(any_ctx.initialize(*tracks));
			REQUIRE(v23_ctx.initialize(*tracks));
			any_ctx.seek(sample_time, sample_rounding_policy::none);
			v23_ctx.seek(sample_time, sample_rounding_policy::none);

			counting_track_writer_t writer_any(num_tracks);
			counting_track_writer_t writer_v23(num_tracks);
			counting_track_writer_t writer_single_v23(num_tracks);
			any_ctx.decompress_tracks(writer_any);
			v23_ctx.decompress_tracks(writer_v23);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
				v23_ctx.decompress_track(track_index, writer_single_v23);

			CHECK(writer_any.out_of_range_writes == 0U);
			CHECK(writer_v23.out_of_range_writes == 0U);
			CHECK(writer_single_v23.out_of_range_writes == 0U);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				INFO("v23 mode=" << mode << " num_tracks=" << num_tracks << " track_index=" << track_index);
				CHECK(writer_any.rotation_writes[track_index] == 1U);
				CHECK(writer_any.translation_writes[track_index] == 1U);
				CHECK(writer_any.scale_writes[track_index] == 1U);
				CHECK(writer_v23.rotation_writes[track_index] == 1U);
				CHECK(writer_v23.translation_writes[track_index] == 1U);
				CHECK(writer_v23.scale_writes[track_index] == 1U);

				const rtm::vqvf expected = raw_tracks[track_index][5U];
				CHECK(rtm::quat_near_equal(rtm::quat_ensure_positive_w(writer_any.output[track_index].rotation), rtm::quat_ensure_positive_w(expected.rotation), 0.002F));
				CHECK(rtm::vector_all_near_equal3(writer_any.output[track_index].translation, expected.translation, 0.002F));
				CHECK(rtm::vector_all_near_equal3(writer_any.output[track_index].scale, expected.scale, 0.002F));

				CHECK(rtm::quat_near_equal(writer_any.output[track_index].rotation, writer_v23.output[track_index].rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_any.output[track_index].translation, writer_v23.output[track_index].translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_any.output[track_index].scale, writer_v23.output[track_index].scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(writer_v23.output[track_index].rotation, writer_single_v23.output[track_index].rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_v23.output[track_index].translation, writer_single_v23.output[track_index].translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_v23.output[track_index].scale, writer_single_v23.output[track_index].scale, 1.0E-5F));
			}

			// Convert to legacy v02_02_00 (MSB-first) and verify exact parity for full pose and single track
			convert_single_segment_clip_v23_to_v22(tracks);
			REQUIRE(tracks->is_valid(true).empty());
			REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_02_00);

			decompression_context<default_transform_decompression_settings> legacy_any_ctx;
			decompression_context<v22_transform_settings_t> legacy_v22_ctx;
			REQUIRE(legacy_any_ctx.initialize(*tracks));
			REQUIRE(legacy_v22_ctx.initialize(*tracks));
			legacy_any_ctx.seek(sample_time, sample_rounding_policy::none);
			legacy_v22_ctx.seek(sample_time, sample_rounding_policy::none);

			counting_track_writer_t writer_legacy_any(num_tracks);
			counting_track_writer_t writer_legacy_v22(num_tracks);
			counting_track_writer_t writer_single_legacy_any(num_tracks);
			counting_track_writer_t writer_single_legacy_v22(num_tracks);
			legacy_any_ctx.decompress_tracks(writer_legacy_any);
			legacy_v22_ctx.decompress_tracks(writer_legacy_v22);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				legacy_any_ctx.decompress_track(track_index, writer_single_legacy_any);
				legacy_v22_ctx.decompress_track(track_index, writer_single_legacy_v22);
			}

			CHECK(writer_legacy_any.out_of_range_writes == 0U);
			CHECK(writer_legacy_v22.out_of_range_writes == 0U);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				INFO("v22 mode=" << mode << " num_tracks=" << num_tracks << " track_index=" << track_index);
				CHECK(writer_legacy_any.rotation_writes[track_index] == 1U);
				CHECK(writer_legacy_any.translation_writes[track_index] == 1U);
				CHECK(writer_legacy_any.scale_writes[track_index] == 1U);
				CHECK(writer_legacy_v22.rotation_writes[track_index] == 1U);
				CHECK(writer_legacy_v22.translation_writes[track_index] == 1U);
				CHECK(writer_legacy_v22.scale_writes[track_index] == 1U);

				CHECK(rtm::quat_near_equal(writer_legacy_any.output[track_index].rotation, writer_v23.output[track_index].rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_legacy_any.output[track_index].translation, writer_v23.output[track_index].translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_legacy_any.output[track_index].scale, writer_v23.output[track_index].scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(writer_legacy_v22.output[track_index].rotation, writer_v23.output[track_index].rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_legacy_v22.output[track_index].translation, writer_v23.output[track_index].translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_legacy_v22.output[track_index].scale, writer_v23.output[track_index].scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(writer_single_legacy_any.output[track_index].rotation, writer_v23.output[track_index].rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_single_legacy_any.output[track_index].translation, writer_v23.output[track_index].translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_single_legacy_any.output[track_index].scale, writer_v23.output[track_index].scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(writer_single_legacy_v22.output[track_index].rotation, writer_v23.output[track_index].rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_single_legacy_v22.output[track_index].translation, writer_v23.output[track_index].translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(writer_single_legacy_v22.output[track_index].scale, writer_v23.output[track_index].scale, 1.0E-5F));
			}

			allocator.deallocate(tracks, tracks->get_size());
		}
	}
}
