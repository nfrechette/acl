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
#include "acl/core/error.h"
#include "acl/core/iallocator.h"
#include "acl/core/memory_utils.h"
#include "acl/core/range_reduction_types.h"
#include "acl/core/scope_profiler.h"
#include "acl/core/track_formats.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/impl/compressed_headers.h"
#include "acl/compression/compression_settings.h"
#include "acl/compression/impl/clip_context.h"
#include "acl/compression/impl/compression_stats.h"

#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		// Smallest ideal segment length that select_ideal_num_samples(..) can pick
		constexpr uint32_t k_min_segment_length_candidate = 10U;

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

		//////////////////////////////////////////////////////////////////////////
		// Picks an ideal segment length for the clip before quantization by comparing
		// exact per-segment metadata overhead against the estimated animated bit cost
		// from per-segment track ranges and rigid shell error tolerances.
		//////////////////////////////////////////////////////////////////////////
		inline void select_ideal_num_samples(
			const clip_context& clip,
			const compression_settings& settings,
			range_reduction_flags8 range_reduction,
			compression_segmenting_settings& segmenting_settings,
			compression_stats_t& compression_stats)
		{
			ACL_ASSERT(clip.num_segments == 1, "clip_context must have a single segment.");

			if (clip.num_samples <= segmenting_settings.max_num_samples || range_reduction == range_reduction_flags8::none)
				return;

			(void)compression_stats;

#if defined(ACL_USE_SJSON)
			scope_profiler segmenting_time;
#endif

			const segment_context& clip_segment = clip.segments[0];
			const uint32_t num_samples = clip.num_samples;
			const uint32_t num_bones = clip.num_bones;

			const bool rr_rot = are_any_enum_flags_set(range_reduction, range_reduction_flags8::rotations);
			const bool rr_trans = are_any_enum_flags_set(range_reduction, range_reduction_flags8::translations);
			const bool rr_scale = clip.has_scale && are_any_enum_flags_set(range_reduction, range_reduction_flags8::scales);
			const bool is_drop_largest = get_rotation_variant(settings.rotation_format) == rotation_variant8::quat_drop_largest;

			// Compute the exact fixed metadata bytes for each segment
			uint32_t format_per_track_size = 0;
			uint32_t segment_range_size = 0;
			uint32_t num_animated_rotations = 0;

			for (uint32_t bone_index = 0; bone_index < num_bones; ++bone_index)
			{
				const transform_streams& bone_stream = clip_segment.bone_streams[bone_index];
				if (bone_stream.is_stripped_from_output())
					continue;

				if (rr_rot && !bone_stream.is_rotation_constant)
				{
					format_per_track_size++;
					segment_range_size += k_segment_range_reduction_num_bytes_per_component * 6U;
					num_animated_rotations++;
				}

				if (rr_trans && !bone_stream.is_translation_constant)
				{
					format_per_track_size++;
					segment_range_size += k_segment_range_reduction_num_bytes_per_component * 6U;
				}

				if (rr_scale && !bone_stream.is_scale_constant)
				{
					format_per_track_size++;
					segment_range_size += k_segment_range_reduction_num_bytes_per_component * (clip.has_uniform_scale ? 2U : 6U);
				}
			}

			if (segment_range_size == 0)
				return;

			// Rotations are padded to groups of 4 for fast decompression
			const uint32_t num_partial_rotations = num_animated_rotations % 4U;
			if (num_partial_rotations != 0)
			{
				const uint32_t rotation_padding = 4U - num_partial_rotations;
				format_per_track_size += rotation_padding;
				segment_range_size += rotation_padding * k_segment_range_reduction_num_bytes_per_component * 6U;
			}

			const uint32_t segment_header_size = settings.metadata.include_contributing_error
				? uint32_t(sizeof(stripped_segment_header_t))
				: uint32_t(sizeof(segment_header));
			const uint32_t segment_meta_bytes = segment_header_size
				+ uint32_t(sizeof(uint32_t))
				+ align_to(align_to(format_per_track_size, 2U) + segment_range_size, 4U);

			const uint32_t candidates[] = { k_min_segment_length_candidate, 12U, 16U, 20U, 24U };
			constexpr uint32_t k_num_candidates = uint32_t(sizeof(candidates) / sizeof(candidates[0]));

			uint32_t evaluated_segment_counts[k_num_candidates] = {};
			uint32_t num_evaluated = 0;

			double best_estimated_bytes = 1e30;
			uint32_t best_ideal_num_samples = segmenting_settings.ideal_num_samples;

			// Weight animated bit savings by 1.25 to account for hierarchical error
			// accumulation across transform chains and worst-frame spikes in longer segments
			constexpr double k_animated_bits_weight = 1.25;

			for (uint32_t candidate_index = 0; candidate_index < k_num_candidates; ++candidate_index)
			{
				const uint32_t candidate_ideal = candidates[candidate_index];
				if (candidate_ideal > segmenting_settings.max_num_samples)
					continue;

				const uint32_t num_segments = compute_num_segments(num_samples, candidate_ideal, segmenting_settings.max_num_samples);

				bool already_evaluated = false;
				for (uint32_t eval_index = 0; eval_index < num_evaluated; ++eval_index)
				{
					if (evaluated_segment_counts[eval_index] == num_segments)
					{
						already_evaluated = true;
						break;
					}
				}

				if (already_evaluated)
					continue;

				evaluated_segment_counts[num_evaluated++] = num_segments;

				const uint32_t base_num_samples = num_samples / num_segments;
				const uint32_t num_extra_samples = num_samples % num_segments;

				double estimated_bits = 0.0;

				for (uint32_t bone_index = 0; bone_index < num_bones; ++bone_index)
				{
					const transform_streams& bone_stream = clip_segment.bone_streams[bone_index];
					if (bone_stream.is_stripped_from_output())
						continue;

					const float precision = clip.clip_shell_metadata[bone_index].precision;
					const float shell_distance = clip.clip_shell_metadata[bone_index].local_shell_distance;
					const float inv_precision = precision > 0.0F ? (2.0F / precision) : 20000.0F;

					if (rr_rot && !bone_stream.is_rotation_constant)
					{
						const float rot_scale = 2.0F * shell_distance * inv_precision;
						const rtm::vector4f clip_extent = clip.ranges[bone_index].rotation.get_extent();
						float clip_ext[4];
						rtm::vector_store(clip_extent, clip_ext);

						uint32_t sample_offset = 0;
						for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
						{
							const uint32_t segment_num_samples = base_num_samples + (segment_index < num_extra_samples ? 1U : 0U);
							rtm::vector4f vmin = rtm::vector_set(1e10F);
							rtm::vector4f vmax = rtm::vector_set(-1e10F);
							rtm::vector4f vmin_abs = rtm::vector_set(2.0F);

							for (uint32_t sample_index = 0; sample_index < segment_num_samples; ++sample_index)
							{
								const rtm::vector4f sample = bone_stream.rotations.get_raw_sample<rtm::vector4f>(sample_offset + sample_index);
								vmin = rtm::vector_min(vmin, sample);
								vmax = rtm::vector_max(vmax, sample);
								if (is_drop_largest)
									vmin_abs = rtm::vector_min(vmin_abs, rtm::vector_abs(sample));
							}

							sample_offset += segment_num_samples;

							float seg_ext[4];
							rtm::vector_store(rtm::vector_sub(vmax, vmin), seg_ext);

							uint32_t dropped_component = 3U;
							float dropped_min_abs = 1.0F;
							if (is_drop_largest)
							{
								float min_abs[4];
								rtm::vector_store(vmin_abs, min_abs);
								for (uint32_t component = 0; component < 3U; ++component)
								{
									if (min_abs[component] > min_abs[dropped_component])
										dropped_component = component;
								}
								dropped_min_abs = rtm::scalar_max(min_abs[dropped_component], 0.1F);
							}

							float max_seg_ext = 0.0F;
							float max_clip_ext = 0.0F;
							for (uint32_t component = 0; component < 4U; ++component)
							{
								if (component == dropped_component)
									continue;
								max_seg_ext = rtm::scalar_max(max_seg_ext, seg_ext[component]);
								max_clip_ext = rtm::scalar_max(max_clip_ext, clip_ext[component]);
							}

							// Rebuild error of the dropped component scales with 1 / |dropped|
							const float seg_rot_scale = rot_scale / dropped_min_abs;
							if (max_seg_ext * seg_rot_scale > 1.0F)
							{
								const float quantized_ext = rtm::scalar_max(max_seg_ext, max_clip_ext / 255.0F);
								const float bits = rtm::scalar_clamp(std::log2(quantized_ext * seg_rot_scale), 3.0F, 23.0F);
								estimated_bits += double(segment_num_samples) * 3.0 * double(bits);
							}
						}
					}

					if (rr_trans && !bone_stream.is_translation_constant)
					{
						const float trans_scale = inv_precision;
						const rtm::vector4f clip_extent = clip.ranges[bone_index].translation.get_extent();
						float clip_ext[4];
						rtm::vector_store(clip_extent, clip_ext);
						const float max_clip_ext = rtm::scalar_max(clip_ext[0], rtm::scalar_max(clip_ext[1], clip_ext[2]));

						uint32_t sample_offset = 0;
						for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
						{
							const uint32_t segment_num_samples = base_num_samples + (segment_index < num_extra_samples ? 1U : 0U);
							rtm::vector4f vmin = rtm::vector_set(1e10F);
							rtm::vector4f vmax = rtm::vector_set(-1e10F);

							for (uint32_t sample_index = 0; sample_index < segment_num_samples; ++sample_index)
							{
								const rtm::vector4f sample = bone_stream.translations.get_raw_sample<rtm::vector4f>(sample_offset + sample_index);
								vmin = rtm::vector_min(vmin, sample);
								vmax = rtm::vector_max(vmax, sample);
							}

							sample_offset += segment_num_samples;

							float seg_ext[4];
							rtm::vector_store(rtm::vector_sub(vmax, vmin), seg_ext);
							const float max_seg_ext = rtm::scalar_max(seg_ext[0], rtm::scalar_max(seg_ext[1], seg_ext[2]));

							if (max_seg_ext * trans_scale > 1.0F)
							{
								const float quantized_ext = rtm::scalar_max(max_seg_ext, max_clip_ext / 255.0F);
								const float bits = rtm::scalar_clamp(std::log2(quantized_ext * trans_scale), 3.0F, 23.0F);
								estimated_bits += double(segment_num_samples) * 3.0 * double(bits);
							}
						}
					}

					if (rr_scale && !bone_stream.is_scale_constant)
					{
						const float scale_scale = shell_distance * inv_precision;
						const rtm::vector4f clip_extent = clip.ranges[bone_index].scale.get_extent();
						float clip_ext[4];
						rtm::vector_store(clip_extent, clip_ext);
						const float max_clip_ext = clip.has_uniform_scale
							? clip_ext[0]
							: rtm::scalar_max(clip_ext[0], rtm::scalar_max(clip_ext[1], clip_ext[2]));
						const double num_components = clip.has_uniform_scale ? 1.0 : 3.0;

						uint32_t sample_offset = 0;
						for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
						{
							const uint32_t segment_num_samples = base_num_samples + (segment_index < num_extra_samples ? 1U : 0U);
							rtm::vector4f vmin = rtm::vector_set(1e10F);
							rtm::vector4f vmax = rtm::vector_set(-1e10F);

							for (uint32_t sample_index = 0; sample_index < segment_num_samples; ++sample_index)
							{
								const rtm::vector4f sample = bone_stream.scales.get_raw_sample<rtm::vector4f>(sample_offset + sample_index);
								vmin = rtm::vector_min(vmin, sample);
								vmax = rtm::vector_max(vmax, sample);
							}

							sample_offset += segment_num_samples;

							float seg_ext[4];
							rtm::vector_store(rtm::vector_sub(vmax, vmin), seg_ext);
							const float max_seg_ext = clip.has_uniform_scale
								? seg_ext[0]
								: rtm::scalar_max(seg_ext[0], rtm::scalar_max(seg_ext[1], seg_ext[2]));

							if (max_seg_ext * scale_scale > 1.0F)
							{
								const float quantized_ext = rtm::scalar_max(max_seg_ext, max_clip_ext / 255.0F);
								const float bits = rtm::scalar_clamp(std::log2(quantized_ext * scale_scale), 3.0F, 23.0F);
								estimated_bits += double(segment_num_samples) * num_components * double(bits);
							}
						}
					}
				}

				const double estimated_bytes = double(num_segments) * double(segment_meta_bytes) + k_animated_bits_weight * (estimated_bits / 8.0);
				if (estimated_bytes < best_estimated_bytes)
				{
					best_estimated_bytes = estimated_bytes;
					best_ideal_num_samples = candidate_ideal;
				}
			}

			segmenting_settings.ideal_num_samples = best_ideal_num_samples;

#if defined(ACL_USE_SJSON)
			compression_stats.segmenting_elapsed_seconds += segmenting_time.get_elapsed_seconds();
#endif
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
			compression_stats.segmenting_elapsed_seconds += segmenting_time.get_elapsed_seconds();
#endif
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
