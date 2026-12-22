#pragma once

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

#include "acl/version.h"
#include "acl/core/iallocator.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/error.h"
#include "acl/core/track_formats.h"
#include "acl/compression/compression_settings.h"
#include "acl/compression/impl/clip_context.h"
#include "acl/compression/impl/normalize.transform.h"
#include "acl/compression/impl/segment.transform.h"
#include "acl/compression/impl/track_stream.h"
#include "acl/math/quatf.h"

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cstdint>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		// With quatf_mrp_variable, aligns animated rotation segments to remain temporally continuous across w = 0
		// (avoiding sign-flip range blowup), guarded so max(|p|) <= 1.5 (equivalently w >= -5/13) to stay well away
		// from the w = -1 singularity. Segments that exceed the guard keep the canonical w >= 0 MRP from convert_rotation_streams(..).
		// Runs before clip range reduction and segmenting using the exact same segment split as segment_streams(..).
		inline void align_mrp_segments(
			iallocator& allocator,
			clip_context& context,
			const clip_context& raw_context,
			const compression_segmenting_settings& segmenting_settings,
			rotation_format8 rotation_format)
		{
			if (rotation_format != rotation_format8::quatf_mrp_variable)
				return;

			ACL_ASSERT(context.num_segments == 1, "context must contain a single segment!");

			segment_context& clip_segment = context.segments[0];
			const segment_context& raw_clip_segment = raw_context.segments[0];
			const uint32_t num_samples = context.num_samples;
			const uint32_t num_transforms = context.num_bones;

			if (num_samples <= 1)
				return;

			// Exact same split as segment_streams(..)
			uint32_t num_estimated_segments = 0;
			uint32_t num_segments = 0;
			uint32_t* num_samples_per_segment = nullptr;
			if (num_samples > segmenting_settings.max_num_samples)
				num_samples_per_segment = split_samples_per_segment(allocator, num_samples, segmenting_settings, num_estimated_segments, num_segments);
			else
				num_segments = 1;

			uint32_t max_segment_samples = num_samples;
			if (num_samples_per_segment != nullptr)
			{
				max_segment_samples = 0;
				for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
					max_segment_samples = std::max(max_segment_samples, num_samples_per_segment[segment_index]);

				// Reuse rotation_dropped_components to carry the per-segment MRP w=0 discontinuity flag (0 = continuous, 1 = discontinuous)
				ACL_ASSERT(context.rotation_dropped_components == nullptr, "rotation_dropped_components already allocated");
				context.num_rotation_dropped_components = num_segments * num_transforms;
				context.rotation_dropped_components = allocate_type_array<uint8_t>(allocator, context.num_rotation_dropped_components);
				std::fill(context.rotation_dropped_components, context.rotation_dropped_components + context.num_rotation_dropped_components, uint8_t(0));
			}

			rtm::vector4f* aligned_quats = allocate_type_array<rtm::vector4f>(allocator, max_segment_samples);

			// For a unit quaternion, |p|^2 = (1 - w) / (1 + w).
			// |p| <= 1.5 <=> (1 - w) / (1 + w) <= 9/4 <=> w >= -5/13.
			constexpr float k_mrp_min_w_guard = -5.0F / 13.0F;

			for (uint32_t transform_index = 0; transform_index < num_transforms; ++transform_index)
			{
				transform_streams& bone_stream = clip_segment.bone_streams[transform_index];
				bone_stream.rotation_dropped_component = 0;
				if (bone_stream.is_rotation_default || bone_stream.is_rotation_constant)
					continue;

				rotation_track_stream& rotations = bone_stream.rotations;
				const rotation_track_stream& raw_rotations = raw_clip_segment.bone_streams[transform_index].rotations;
				ACL_ASSERT(rotations.get_num_samples() == num_samples, "Expected an animated rotation");

				bool track_modified = false;
				uint32_t first_sample_index = 0;
				for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
				{
					const uint32_t num_segment_samples = num_samples_per_segment != nullptr ? num_samples_per_segment[segment_index] : num_samples;

					// Enforce internal temporal continuity within the segment
					rtm::vector4f prev = rtm::quat_to_vector(raw_rotations.get_raw_sample<rtm::quatf>(first_sample_index));
					aligned_quats[0] = prev;
					float sum_w = float(rtm::vector_get_w(prev));

					for (uint32_t local_index = 1; local_index < num_segment_samples; ++local_index)
					{
						rtm::vector4f curr = rtm::quat_to_vector(raw_rotations.get_raw_sample<rtm::quatf>(first_sample_index + local_index));
						if (float(rtm::vector_dot(prev, curr)) < 0.0F)
							curr = rtm::vector_neg(curr);

						aligned_quats[local_index] = curr;
						sum_w += float(rtm::vector_get_w(curr));
						prev = curr;
					}

					// Align segment mean to w >= 0 so the segment stays away from w = -1
					const bool negate_segment = sum_w < 0.0F;
					float min_w = 1.0F;
					for (uint32_t local_index = 0; local_index < num_segment_samples; ++local_index)
					{
						if (negate_segment)
							aligned_quats[local_index] = rtm::vector_neg(aligned_quats[local_index]);

						min_w = rtm::scalar_min(min_w, float(rtm::vector_get_w(aligned_quats[local_index])));
					}

					// Only rewrite if the segment actually crosses w = 0 and stays within the |p| <= 1.5 guard.
					// If it crosses w = 0 and exceeds the guard, it keeps canonical w >= 0 MRP and is marked discontinuous
					// (bit 5 in format_per_track_data) so decompression uses quaternion-space NLERP for that segment.
					uint8_t is_discontinuous = 0;
					if (min_w < 0.0F)
					{
						if (min_w >= k_mrp_min_w_guard)
						{
							for (uint32_t local_index = 0; local_index < num_segment_samples; ++local_index)
								rotations.set_raw_sample(first_sample_index + local_index, quat_to_mrp(rtm::vector_to_quat(aligned_quats[local_index])));

							track_modified = true;
						}
						else
						{
							is_discontinuous = 1;
						}
					}

					if (context.rotation_dropped_components != nullptr)
						context.rotation_dropped_components[(size_t(segment_index) * num_transforms) + transform_index] = is_discontinuous;
					else
						bone_stream.rotation_dropped_component = is_discontinuous;

					first_sample_index += num_segment_samples;
				}

				if (track_modified)
					context.ranges[transform_index].rotation = calculate_track_range(rotations, true);
			}

			deallocate_type_array(allocator, aligned_quats, max_segment_samples);
			deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
