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

#include "acl/version.h"
#include "acl/core/iallocator.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/error.h"
#include "acl/core/scope_profiler.h"
#include "acl/compression/compression_settings.h"
#include "acl/compression/impl/clip_context.h"
#include "acl/compression/impl/compression_stats.h"

#include <algorithm>
#include <cstdint>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		//////////////////////////////////////////////////////////////////////////
		// Computes the number of segments for a clip with more than max_num_samples samples.
		// Picks the segment count closest to num_samples / ideal_num_samples while keeping
		// every segment at or below max_num_samples and preserving the decompression lookup
		// invariant: (num_samples % num_segments) <= 2 * (num_samples / num_segments).
		// See decompression.transform.h for the segment lookup loop.
		//////////////////////////////////////////////////////////////////////////
		inline uint32_t compute_num_segments(uint32_t num_samples, uint32_t ideal_num_samples, uint32_t max_num_samples)
		{
			ACL_ASSERT(num_samples > max_num_samples, "Expected num_samples > max_num_samples");
			ACL_ASSERT(ideal_num_samples >= 8U && ideal_num_samples <= max_num_samples, "Invalid segment settings");

			// Smallest segment count that keeps every segment at or below max_num_samples (always >= 2)
			const uint32_t min_num_segments = ((num_samples - 1U) / max_num_samples) + 1U;
			const uint32_t nearest_num_segments = (num_samples + (ideal_num_samples / 2U)) / ideal_num_samples;
			uint32_t num_segments = std::max<uint32_t>(min_num_segments, nearest_num_segments);

			// Keep the decompression lookup invariant: remainder <= 2 * (num_samples / num_segments)
			const uint32_t approx_num_samples = num_samples / num_segments;
			const uint32_t remainder = num_samples % num_segments;
			if (remainder > 2U * approx_num_samples)
			{
				const uint32_t floored_num_segments = num_samples / ideal_num_samples;
				if (floored_num_segments >= min_num_segments && (num_samples % floored_num_segments) <= 2U * (num_samples / floored_num_segments))
				{
					num_segments = floored_num_segments;
				}
				else
				{
					// Fall back to the largest segment count with the same floored segment size;
					// its remainder is strictly less than approx_num_samples.
					num_segments = num_samples / approx_num_samples;
				}
			}

			ACL_ASSERT(num_segments >= 2U, "Expected at least 2 segments");
			ACL_ASSERT(((num_samples + num_segments - 1U) / num_segments) <= max_num_samples, "Segment exceeds max_num_samples");
			ACL_ASSERT((num_samples % num_segments) <= 2U * (num_samples / num_segments), "Decompression segment lookup invariant violated");
			return num_segments;
		}

		//////////////////////////////////////////////////////////////////////////
		// Splits num_samples evenly across segments of size base or base + 1, with the
		// larger segments first. To find the segment of a sample during decompression,
		// divide num_samples by num_segments to get the floored segment size, then divide
		// the sample index by that value and search the 4-entry window around it.
		//
		// If num_samples is less than or equal to max_num_samples, the clip stays a single
		// segment and this function returns nullptr.
		//
		// Use out_num_estimated_segments to free the returned buffer.
		//////////////////////////////////////////////////////////////////////////
		inline uint32_t* split_samples_per_segment(iallocator& allocator, uint32_t num_samples, const compression_segmenting_settings& settings, uint32_t& out_num_estimated_segments, uint32_t& out_num_segments)
		{
			if (num_samples <= settings.max_num_samples)
			{
				out_num_estimated_segments = 0;
				out_num_segments = 0;
				return nullptr;
			}

			const uint32_t num_segments = compute_num_segments(num_samples, settings.ideal_num_samples, settings.max_num_samples);
			uint32_t* num_samples_per_segment = allocate_type_array<uint32_t>(allocator, num_segments);

			const uint32_t base_num_samples = num_samples / num_segments;
			const uint32_t num_extra_samples = num_samples % num_segments;
			for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
				num_samples_per_segment[segment_index] = base_num_samples + (segment_index < num_extra_samples ? 1U : 0U);

			out_num_estimated_segments = num_segments;
			out_num_segments = num_segments;
			return num_samples_per_segment;
		}

		inline void segment_streams(
			iallocator& allocator,
			clip_context& clip,
			const compression_segmenting_settings& settings,
			compression_stats_t& compression_stats)
		{
			ACL_ASSERT(clip.num_segments == 1, "clip_context must have a single segment.");
			ACL_ASSERT(settings.ideal_num_samples <= settings.max_num_samples, "Invalid num samples for segmenting settings. %u > %u", settings.ideal_num_samples, settings.max_num_samples);

			if (clip.num_samples <= settings.max_num_samples)
				return;

			(void)compression_stats;

#if defined(ACL_USE_SJSON)
			scope_profiler segmenting_time;
#endif

			// We split our samples over multiple segments, but some might be empty at the end after re-balancing
			uint32_t num_estimated_segments = 0;
			uint32_t num_segments = 0;
			uint32_t* num_samples_per_segment = split_samples_per_segment(allocator, clip.num_samples, settings, num_estimated_segments, num_segments);
			ACL_ASSERT(num_samples_per_segment != nullptr, "Expected at least one segment");

			ACL_ASSERT(clip.rotation_dropped_components == nullptr || clip.num_rotation_dropped_components == size_t(num_segments) * clip.num_bones, "The dropped rotation components do not match the segments");

			segment_context* clip_segment = clip.segments;
			clip.segments = allocate_type_array<segment_context>(allocator, num_segments);
			clip.num_segments = num_segments;

			uint32_t clip_sample_index = 0;
			for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
			{
				const uint32_t num_samples_in_segment = num_samples_per_segment[segment_index];

				segment_context& segment = clip.segments[segment_index];
				segment.clip = &clip;
				segment.bone_streams = allocate_type_array<transform_streams>(allocator, clip.num_bones);
				segment.ranges = nullptr;
				segment.contributing_error = nullptr;
				segment.num_bones = clip.num_bones;
				segment.num_samples_allocated = num_samples_in_segment;
				segment.num_samples = num_samples_in_segment;
				segment.clip_sample_offset = clip_sample_index;
				segment.segment_index = segment_index;
				segment.are_rotations_normalized = false;
				segment.are_translations_normalized = false;
				segment.are_scales_normalized = false;
				segment.animated_rotation_bit_size = 0;
				segment.animated_translation_bit_size = 0;
				segment.animated_scale_bit_size = 0;
				segment.animated_pose_bit_size = 0;
				segment.animated_data_size = 0;
				segment.range_data_size = 0;
				segment.total_header_size = 0;

				for (uint32_t bone_index = 0; bone_index < clip.num_bones; ++bone_index)
				{
					const transform_streams& clip_bone_stream = clip_segment->bone_streams[bone_index];
					transform_streams& segment_bone_stream = segment.bone_streams[bone_index];

					segment_bone_stream.segment = &segment;
					segment_bone_stream.bone_index = bone_index;
					segment_bone_stream.parent_bone_index = clip_bone_stream.parent_bone_index;
					segment_bone_stream.output_index = clip_bone_stream.output_index;
					segment_bone_stream.default_value = clip_bone_stream.default_value;

					// With a drop largest rotation format, each segment can drop another rotation component
					if (clip.rotation_dropped_components != nullptr)
						segment_bone_stream.rotation_dropped_component = clip.rotation_dropped_components[(size_t(segment_index) * clip.num_bones) + bone_index];
					else
						segment_bone_stream.rotation_dropped_component = clip_bone_stream.rotation_dropped_component;

					if (clip_bone_stream.is_rotation_constant)
					{
						segment_bone_stream.rotations = clip_bone_stream.rotations.duplicate();
					}
					else
					{
						const uint32_t sample_size = clip_bone_stream.rotations.get_sample_size();
						rotation_track_stream rotations(allocator, num_samples_in_segment, sample_size, clip_bone_stream.rotations.get_sample_rate(), clip_bone_stream.rotations.get_rotation_format(), clip_bone_stream.rotations.get_bit_rate());
						std::memcpy(rotations.get_raw_sample_ptr(0), clip_bone_stream.rotations.get_raw_sample_ptr(clip_sample_index), size_t(num_samples_in_segment) * sample_size);

						segment_bone_stream.rotations = std::move(rotations);
					}

					if (clip_bone_stream.is_translation_constant)
					{
						segment_bone_stream.translations = clip_bone_stream.translations.duplicate();
					}
					else
					{
						const uint32_t sample_size = clip_bone_stream.translations.get_sample_size();
						translation_track_stream translations(allocator, num_samples_in_segment, sample_size, clip_bone_stream.translations.get_sample_rate(), clip_bone_stream.translations.get_vector_format(), clip_bone_stream.translations.get_bit_rate());
						std::memcpy(translations.get_raw_sample_ptr(0), clip_bone_stream.translations.get_raw_sample_ptr(clip_sample_index), size_t(num_samples_in_segment) * sample_size);

						segment_bone_stream.translations = std::move(translations);
					}

					if (clip_bone_stream.is_scale_constant)
					{
						segment_bone_stream.scales = clip_bone_stream.scales.duplicate();
					}
					else
					{
						const uint32_t sample_size = clip_bone_stream.scales.get_sample_size();
						scale_track_stream scales(allocator, num_samples_in_segment, sample_size, clip_bone_stream.scales.get_sample_rate(), clip_bone_stream.scales.get_vector_format(), clip_bone_stream.scales.get_bit_rate());
						std::memcpy(scales.get_raw_sample_ptr(0), clip_bone_stream.scales.get_raw_sample_ptr(clip_sample_index), size_t(num_samples_in_segment) * sample_size);

						segment_bone_stream.scales = std::move(scales);
					}

					segment_bone_stream.is_rotation_constant = clip_bone_stream.is_rotation_constant;
					segment_bone_stream.is_rotation_default = clip_bone_stream.is_rotation_default;
					segment_bone_stream.is_translation_constant = clip_bone_stream.is_translation_constant;
					segment_bone_stream.is_translation_default = clip_bone_stream.is_translation_default;
					segment_bone_stream.is_scale_constant = clip_bone_stream.is_scale_constant;
					segment_bone_stream.is_scale_default = clip_bone_stream.is_scale_default;

					// Extract our potential segment constant values now before we normalize over the segment
					segment_bone_stream.constant_rotation = segment_bone_stream.rotations.get_raw_sample<rtm::vector4f>(0);
					segment_bone_stream.constant_translation = segment_bone_stream.translations.get_raw_sample<rtm::vector4f>(0);
					segment_bone_stream.constant_scale = segment_bone_stream.scales.get_raw_sample<rtm::vector4f>(0);
				}

				clip_sample_index += num_samples_in_segment;
			}

			deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);
			destroy_segment_context(allocator, *clip_segment);
			deallocate_type_array(allocator, clip_segment, 1);

#if defined(ACL_USE_SJSON)
			compression_stats.segmenting_elapsed_seconds = segmenting_time.get_elapsed_seconds();
#endif
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
