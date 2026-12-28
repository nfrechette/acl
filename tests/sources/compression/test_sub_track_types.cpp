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
#include <acl/core/track_writer.h>
#include <acl/decompression/decompress.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

using namespace acl;

namespace
{
	struct counting_track_writer_t : public track_writer
	{
		iallocator& allocator;
		std::vector<uint32_t> rotation_writes;
		std::vector<uint32_t> translation_writes;
		std::vector<uint32_t> scale_writes;
		std::vector<uint32_t> variable_default_rotation_calls;
		std::vector<uint32_t> variable_default_translation_calls;
		std::vector<uint32_t> variable_default_scale_calls;
		rtm::vqvf* output;
		uint32_t num_tracks;
		uint32_t out_of_range_writes = 0U;

		counting_track_writer_t(iallocator& allocator_, uint32_t num_tracks_)
			: allocator(allocator_)
			, rotation_writes(num_tracks_, 0U)
			, translation_writes(num_tracks_, 0U)
			, scale_writes(num_tracks_, 0U)
			, variable_default_rotation_calls(num_tracks_, 0U)
			, variable_default_translation_calls(num_tracks_, 0U)
			, variable_default_scale_calls(num_tracks_, 0U)
			, output(allocate_type_array<rtm::vqvf>(allocator_, num_tracks_))
			, num_tracks(num_tracks_)
		{
			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
				output[track_index] = rtm::vqv_identity();
		}

		~counting_track_writer_t()
		{
			deallocate_type_array(allocator, output, num_tracks);
		}

		counting_track_writer_t(const counting_track_writer_t&) = delete;
		counting_track_writer_t& operator=(const counting_track_writer_t&) = delete;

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

		counting_track_writer_t writer(allocator, num_tracks);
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

		counting_track_writer_t writer(allocator, num_tracks);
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
