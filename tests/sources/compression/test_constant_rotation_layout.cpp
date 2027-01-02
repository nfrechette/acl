////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2027 Nicholas Frechette & Animation Compression Library contributors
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
#include <acl/core/compressed_tracks.h>
#include <acl/core/compressed_tracks_version.h>
#include <acl/core/hash.h>
#include <acl/core/memory_utils.h>
#include <acl/core/impl/compressed_headers.h>
#include <acl/core/impl/debug_track_writer.h>
#include <acl/decompression/decompress.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqf.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

using namespace acl;
using namespace acl::acl_impl;

namespace
{
	struct const_rot_settings_any_always_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::any; }
		static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return rotation_normalization_policy_t::always; }
	};

	struct const_rot_settings_any_lerp_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::any; }
		static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return rotation_normalization_policy_t::lerp_only; }
	};

	struct const_rot_settings_v23_always_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_03_99_0; }
		static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return rotation_normalization_policy_t::always; }
	};

	struct const_rot_settings_v23_lerp_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_03_99_0; }
		static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return rotation_normalization_policy_t::lerp_only; }
	};

	struct const_rot_settings_v22_always_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
		static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return rotation_normalization_policy_t::always; }
	};

	struct const_rot_settings_v22_lerp_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
		static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return rotation_normalization_policy_t::lerp_only; }
	};

	// Builds distinct unit quaternions that cycle the largest component across W, X, Y, and Z
	rtm::quatf make_distinct_constant_rotation(uint32_t index)
	{
		const float a = 0.08F + 0.013F * float(index % 17U);
		const float b = -0.11F + 0.017F * float((index * 3U) % 13U);
		const float c = 0.06F - 0.011F * float((index * 5U) % 11U);
		const float big = 0.85F + 0.005F * float(index % 7U);

		rtm::quatf q;
		switch (index % 4U)
		{
		case 0U:
			q = rtm::quat_set(a, b, c, big);	// Largest is W
			break;
		case 1U:
			q = rtm::quat_set(big, a, b, c);	// Largest is X
			break;
		case 2U:
			q = rtm::quat_set(b, big, c, a);	// Largest is Y
			break;
		default:
			q = rtm::quat_set(c, a, big, b);	// Largest is Z
			break;
		}

		return rtm::quat_ensure_positive_w(rtm::quat_normalize(q));
	}

	void copy_field_le_to_be(uint8_t* dst, const uint8_t* src, uint64_t bit_offset, uint32_t num_bits)
	{
		uint32_t value = 0U;
		memcpy_bits_le(&value, 0U, src, bit_offset, num_bits);
		uint32_t value_be = byte_swap(value << (32U - num_bits));
		memcpy_bits_be(dst, bit_offset, &value_be, 0U, num_bits);
	}

	// Converts a single-segment v02_03_99_0 vqf clip to v02_02_00 in-place
	// (header, MSB-first sub-track types, 4-wide constant rotations, and big-endian animated samples).
	void convert_vqf_clip_v23_to_v22(compressed_tracks* tracks)
	{
		uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
		tracks_header_v2_t v2_header = {};
		std::memcpy(&v2_header, raw_bytes + sizeof(raw_buffer_header), sizeof(v2_header));

		const rotation_format8 rot_format = v2_header.get_rotation_format();
		const vector_format8 trans_format = v2_header.get_translation_format();
		const bool is_rot_var = is_rotation_format_variable(rot_format);
		const bool is_trans_var = is_vector_format_variable(trans_format);
		const uint32_t num_rot_full_components = (rot_format == rotation_format8::quatf_full) ? 4U : 3U;

		transform_tracks_header& transform_header = get_transform_tracks_header(*tracks);
		REQUIRE(!transform_header.has_multiple_segments());

		// Convert animated samples from LE to BE
		const uint32_t num_rot = transform_header.num_animated_rotation_sub_tracks;
		const uint32_t num_rot_padded = align_to(num_rot, 4U);
		const uint32_t num_trans = transform_header.num_animated_translation_sub_tracks;

		segment_header& seg = transform_header.get_segment_headers()[0];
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
				if (is_rot_var)
				{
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
				}
				else
				{
					for (uint32_t i = 0U; i < num_rot; ++i)
					{
						for (uint32_t c = 0U; c < num_rot_full_components; ++c)
						{
							copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, 32U);
							bit_offset += 32U;
						}
					}
				}

				if (is_trans_var)
				{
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
				}
				else
				{
					for (uint32_t i = 0U; i < num_trans; ++i)
					{
						for (uint32_t c = 0U; c < 3U; ++c)
						{
							copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, 32U);
							bit_offset += 32U;
						}
					}
				}
			}
			REQUIRE(bit_offset == uint64_t(pose_bit_size) * seg_num_samples);
			std::memcpy(animated_data, be_animated.data(), animated_byte_size);
		}

		// Convert drop-component constant rotations from 8-wide SoA back to 4-wide SoA
		const uint32_t num_const_rot = transform_header.num_constant_rotation_samples;
		if (get_rotation_variant(rot_format) != rotation_variant8::quat && num_const_rot != 0U)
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

		// Reverse packed sub-track types from LSB-first to MSB-first
		const uint32_t num_tracks = v2_header.num_tracks;
		const uint32_t num_sub_tracks_per_bone = v2_header.get_has_scale() ? 3U : 2U;
		const uint32_t num_sub_track_entries = ((num_tracks + k_num_sub_tracks_per_packed_entry - 1U) / k_num_sub_tracks_per_packed_entry) * num_sub_tracks_per_bone;
		packed_sub_track_types* sub_track_types = transform_header.get_sub_track_types();
		for (uint32_t entry_index = 0U; entry_index < num_sub_track_entries; ++entry_index)
			sub_track_types[entry_index].types = reverse_packed_sub_track_types(sub_track_types[entry_index].types);

		// Rewrite header to v02_02_00 and recompute hash
		tracks_header_v1_t v1_header = {};
		v1_header.tag = v2_header.tag;
		v1_header.version = compressed_tracks_version16::v02_02_00;
		v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
		v1_header.track_type = v2_header.get_track_type();
		v1_header.num_tracks = num_tracks;
		v1_header.num_samples = v2_header.num_samples;
		v1_header.sample_rate = float(v2_header.get_sample_rate());
		v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
		std::memcpy(raw_bytes + sizeof(raw_buffer_header), &v1_header, sizeof(v1_header));

		raw_buffer_header* buf_header = reinterpret_cast<raw_buffer_header*>(raw_bytes);
		buf_header->hash = hash32(raw_bytes + sizeof(raw_buffer_header), buf_header->size - sizeof(raw_buffer_header));
	}

	template<class settings_type>
	void decompress_and_verify_rotations(
		iallocator& allocator,
		const compressed_tracks& tracks,
		const std::vector<rtm::quatf>& expected_rotations,
		double sample_time,
		float tolerance)
	{
		const uint32_t num_tracks = uint32_t(expected_rotations.size());

		decompression_context<settings_type> ctx;
		REQUIRE(ctx.initialize(tracks));
		ctx.seek(sample_time, sample_rounding_policy::none);

		debug_track_writer full_writer(allocator, track_type8::vqvf, num_tracks);
		debug_track_writer single_writer(allocator, track_type8::vqvf, num_tracks);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			full_writer.get_vqvf_tracks()[track_index] = rtm::vqv_identity();
			single_writer.get_vqvf_tracks()[track_index] = rtm::vqv_identity();
		}

		ctx.decompress_tracks(full_writer);

		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			ctx.decompress_track(track_index, single_writer);

		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			const rtm::quatf expected = rtm::quat_ensure_positive_w(expected_rotations[track_index]);
			const rtm::quatf got_full = rtm::quat_ensure_positive_w(full_writer.get_vqvf_tracks()[track_index].rotation);
			const rtm::quatf got_single = rtm::quat_ensure_positive_w(single_writer.get_vqvf_tracks()[track_index].rotation);

			INFO("track_index=" << track_index);
			CHECK(rtm::quat_near_equal(expected, got_full, tolerance));
			CHECK(rtm::quat_near_equal(expected, got_single, tolerance));
			CHECK(rtm::quat_near_equal(got_full, got_single, 1.0E-5F));
		}
	}
}

TEST_CASE("constant rotation 8-wide layout binary format", "[compression][decompression][constant_rotations]")
{
	ansi_allocator allocator;

	// Verify exact binary layout for partial and multi-group counts (5, 7, 8, 13, 16, 21)
	const uint32_t counts[] = { 1U, 4U, 5U, 6U, 7U, 8U, 9U, 13U, 16U, 21U };
	const uint32_t num_samples = 4U;
	const double sample_rate = 30.0;

	for (uint32_t num_const : counts)
	{
		track_array_vqf raw_tracks(allocator, num_const);
		std::vector<rtm::quatf> expected(num_const);

		for (uint32_t track_index = 0U; track_index < num_const; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			const rtm::quatf rot = make_distinct_constant_rotation(track_index);
			expected[track_index] = rot;

			track_vqf track_ = track_vqf::make_reserve(desc, allocator, num_samples, sample_rate);
			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
				track_[sample_index] = rtm::vq_set(rot, rtm::vector_zero());
			raw_tracks[track_index] = std::move(track_);
		}

		compression_settings settings = get_default_compression_settings();
		settings.rotation_format = rotation_format8::quatf_drop_w_full;
		settings.translation_format = vector_format8::vector3f_full;

		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);
		REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_03_99_0);

		const transform_tracks_header& transform_header = get_transform_tracks_header(*tracks);
		REQUIRE(transform_header.num_constant_rotation_samples == num_const);

		const uint8_t* constant_data = transform_header.get_constant_track_data();
		for (uint32_t group_start = 0U; group_start < num_const; group_start += 8U)
		{
			const uint32_t remaining = num_const - group_start;
			const uint32_t group_size = remaining < 8U ? remaining : 8U;
			const uint8_t* group_ptr = constant_data + group_start * 3U * sizeof(float);

			for (uint32_t i = 0U; i < group_size; ++i)
			{
#if ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT == 1
				const uint32_t slot = (group_size == 8U) ? ((i >> 1U) | ((i & 1U) << 2U)) : i;
#else
				const uint32_t slot = i;
#endif
				float x = 0.0F;
				float y = 0.0F;
				float z = 0.0F;
				std::memcpy(&x, group_ptr + (slot + group_size * 0U) * sizeof(float), sizeof(float));
				std::memcpy(&y, group_ptr + (slot + group_size * 1U) * sizeof(float), sizeof(float));
				std::memcpy(&z, group_ptr + (slot + group_size * 2U) * sizeof(float), sizeof(float));

				const rtm::quatf ref = expected[group_start + i];
				INFO("num_const=" << num_const << " index=" << (group_start + i));
				CHECK(rtm::scalar_near_equal(x, rtm::quat_get_x(ref), 1.0E-6F));
				CHECK(rtm::scalar_near_equal(y, rtm::quat_get_y(ref), 1.0E-6F));
				CHECK(rtm::scalar_near_equal(z, rtm::quat_get_z(ref), 1.0E-6F));
			}
		}

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("constant rotation counts across all mod 8 and mod 16 boundaries and formats", "[compression][decompression][constant_rotations]")
{
	ansi_allocator allocator;

	const uint32_t constant_counts[] = {
		0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U,
		8U, 9U, 10U, 11U, 12U, 13U, 14U, 15U,
		16U, 17U, 20U, 21U, 23U, 24U, 25U, 29U, 31U, 32U, 33U
	};

	const rotation_format8 rotation_formats[] = {
		rotation_format8::quatf_full,
		rotation_format8::quatf_drop_w_full,
		rotation_format8::quatf_drop_largest_full,
		rotation_format8::quatf_drop_w_variable,
		rotation_format8::quatf_drop_largest_variable,
	};

	const uint32_t num_samples = 4U;
	const double sample_rate = 30.0;

	for (rotation_format8 rot_format : rotation_formats)
	{
		for (uint32_t num_const : constant_counts)
		{
			// For num_const == 0, keep 1 default track so the clip is non-empty
			const uint32_t num_tracks = (num_const == 0U) ? 1U : num_const;
			track_array_vqf raw_tracks(allocator, num_tracks);
			std::vector<rtm::quatf> expected(num_tracks, rtm::quat_identity());

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				track_desc_transformf desc;
				desc.output_index = track_index;
				desc.precision = 0.0001F;
				desc.shell_distance = 1.0F;

				const rtm::quatf rot = (num_const == 0U) ? rtm::quat_identity() : make_distinct_constant_rotation(track_index);
				expected[track_index] = rot;

				track_vqf track_ = track_vqf::make_reserve(desc, allocator, num_samples, sample_rate);
				for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
					track_[sample_index] = rtm::vq_set(rot, rtm::vector_zero());
				raw_tracks[track_index] = std::move(track_);
			}

			compression_settings settings = get_default_compression_settings();
			settings.rotation_format = rot_format;
			settings.translation_format = vector_format8::vector3f_variable;
			settings.keyframe_stripping.strip_trivial = false;

			output_stats stats;
			compressed_tracks* tracks = nullptr;
			const error_result err = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
			INFO("rot_format=" << int(rot_format) << " num_const=" << num_const << " err=" << err.c_str());
			REQUIRE(err.empty());
			REQUIRE(tracks != nullptr);
			REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_03_99_0);
			REQUIRE(get_transform_tracks_header(*tracks).num_constant_rotation_samples == num_const);

			const double sample_time = 1.5 / sample_rate;
			decompress_and_verify_rotations<const_rot_settings_any_always_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);
			decompress_and_verify_rotations<const_rot_settings_any_lerp_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);
			decompress_and_verify_rotations<const_rot_settings_v23_always_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);
			decompress_and_verify_rotations<const_rot_settings_v23_lerp_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);

			// Convert to legacy v02_02_00 and verify exact parity
			convert_vqf_clip_v23_to_v22(tracks);
			REQUIRE(tracks->is_valid(true).empty());
			REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_02_00);

			decompress_and_verify_rotations<const_rot_settings_any_always_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);
			decompress_and_verify_rotations<const_rot_settings_any_lerp_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);
			decompress_and_verify_rotations<const_rot_settings_v22_always_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);
			decompress_and_verify_rotations<const_rot_settings_v22_lerp_t>(allocator, *tracks, expected, sample_time, 1.0E-4F);

			allocator.deallocate(tracks, tracks->get_size());
		}
	}
}

TEST_CASE("constant rotations mixed with default and animated tracks", "[compression][decompression][constant_rotations]")
{
	ansi_allocator allocator;

	// Interleave default, constant, and animated tracks across multiple 16-track bitset words
	const uint32_t constant_counts[] = { 1U, 4U, 5U, 7U, 8U, 9U, 13U, 15U, 16U, 17U, 21U, 24U, 33U };
	const uint32_t num_samples = 8U;
	const double sample_rate = 30.0;

	for (uint32_t target_const : constant_counts)
	{
		// Place 1 default and 1 animated track around constant tracks to exercise cache refills across bitset words
		const uint32_t num_tracks = target_const + 6U;
		track_array_vqf raw_tracks(allocator, num_tracks);
		std::vector<rtm::quatf> expected_at_frame3(num_tracks, rtm::quat_identity());

		uint32_t const_written = 0U;
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			const bool is_default = (track_index == 0U || track_index == 7U || track_index == 17U) && (num_tracks - track_index > target_const - const_written);
			const bool is_animated = !is_default && (track_index == 3U || track_index == 12U || track_index == num_tracks - 1U) && (num_tracks - track_index > target_const - const_written);

			track_vqf track_ = track_vqf::make_reserve(desc, allocator, num_samples, sample_rate);
			if (is_default)
			{
				for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
					track_[sample_index] = rtm::vq_identity();
				expected_at_frame3[track_index] = rtm::quat_identity();
			}
			else if (is_animated)
			{
				for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
				{
					const float phase = float(sample_index) * 0.25F + float(track_index) * 0.4F;
					const rtm::quatf rot = rtm::quat_from_euler(0.5F * std::sin(phase), 0.3F * std::cos(phase), 0.2F * std::sin(phase * 1.3F));
					track_[sample_index] = rtm::vq_set(rot, rtm::vector_set(std::sin(phase), std::cos(phase), float(sample_index) * 0.2F));
				}
				expected_at_frame3[track_index] = track_[3U].rotation;
			}
			else
			{
				const rtm::quatf rot = make_distinct_constant_rotation(const_written);
				const_written++;
				for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
					track_[sample_index] = rtm::vq_set(rot, rtm::vector_zero());
				expected_at_frame3[track_index] = rot;
			}

			raw_tracks[track_index] = std::move(track_);
		}

		compression_settings settings = get_default_compression_settings();
		settings.keyframe_stripping.strip_trivial = false;

		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);
		REQUIRE(get_transform_tracks_header(*tracks).num_constant_rotation_samples == const_written);

		const double sample_time = 3.0 / sample_rate;
		decompress_and_verify_rotations<const_rot_settings_any_always_t>(allocator, *tracks, expected_at_frame3, sample_time, 0.002F);
		decompress_and_verify_rotations<const_rot_settings_v23_lerp_t>(allocator, *tracks, expected_at_frame3, sample_time, 0.002F);

		convert_vqf_clip_v23_to_v22(tracks);
		REQUIRE(tracks->is_valid(true).empty());

		decompress_and_verify_rotations<const_rot_settings_any_always_t>(allocator, *tracks, expected_at_frame3, sample_time, 0.002F);
		decompress_and_verify_rotations<const_rot_settings_v22_lerp_t>(allocator, *tracks, expected_at_frame3, sample_time, 0.002F);

		allocator.deallocate(tracks, tracks->get_size());
	}
}
