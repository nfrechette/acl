#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2025 Nicholas Frechette & Animation Compression Library contributors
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
#include "acl/core/track_writer.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/impl/bit_cast.impl.h"
#include "acl/decompression/impl/steps/step_context.h"

#include <rtm/math.h>

#include <cstdint>

// Controls which variant to use for this decompression step
// 0: ACL 2.1 (baseline + minor tweaks) (aka unrolled)
// 1: Hybrid unrolled/CTZ bit scan
#define ACL_IMPL_STEP_CURRENT_VARIANT 1

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
#if ACL_IMPL_STEP_CURRENT_VARIANT == 0 // ACL 2.1 (baseline + minor tweaks)
		template<class track_writer_type>
		ACL_IMPL_DEBUG_FORCE_INLINE RTM_DISABLE_SECURITY_COOKIE_CHECK
		void step_unpack_constant_scales(
			const packed_sub_track_types* scale_sub_track_types,
			uint32_t last_entry_index,
			const uint8_t* constant_data_scales,
			bool is_uniform_scale,
			bool is_legacy_sub_track_types,
			track_writer_type& writer)
		{
			if (track_writer_type::skip_all_scales())
				return;

			// A uniform scale stores only its X component
			const uint32_t scale_sample_size = is_uniform_scale ? uint32_t(sizeof(float)) : uint32_t(sizeof(rtm::float3f));

			const packed_sub_track_types* scale_sub_track_types_last = scale_sub_track_types + last_entry_index;

			uint32_t track_index = 0;

			while (scale_sub_track_types <= scale_sub_track_types_last)
			{
				uint32_t sub_track_types = scale_sub_track_types->types;
				if (is_legacy_sub_track_types)
					sub_track_types = reverse_packed_sub_track_types(sub_track_types);

				// Mask out everything but constant sub-tracks, this way we can early out when we iterate
				// Use and_not(..) to load our sub-track types directly from memory on x64 with BMI
				uint32_t packed_entry = and_not(~0x55555555U, sub_track_types);

				uint32_t curr_entry_track_index = track_index;

				// We might early out below, always skip 16 tracks
				track_index += 16;
				scale_sub_track_types++;

				// Process 4 sub-tracks at a time
				while (packed_entry != 0)
				{
					const uint32_t packed_group = packed_entry;
					const uint32_t curr_group_track_index = curr_entry_track_index;

					// Move to the next group
					packed_entry >>= 8U;
					curr_entry_track_index += 4;

					if ((packed_group & 0x55U) == 0)
						continue;	// This group contains no constant sub-tracks, skip it

					if ((packed_group & 0x01U) != 0)
					{
						const uint32_t track_index0 = curr_group_track_index + 0;

						const uint8_t* scale_ptr = constant_data_scales;
						constant_data_scales += scale_sample_size;

						if (!writer.skip_track_scale(track_index0))
						{
							const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
							ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

							acl_impl::write_scale(writer, track_index0, scale, is_uniform_scale);
						}
					}

					if ((packed_group & 0x04U) != 0)
					{
						const uint32_t track_index1 = curr_group_track_index + 1;

						const uint8_t* scale_ptr = constant_data_scales;
						constant_data_scales += scale_sample_size;

						if (!writer.skip_track_scale(track_index1))
						{
							const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
							ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

							acl_impl::write_scale(writer, track_index1, scale, is_uniform_scale);
						}
					}

					if ((packed_group & 0x10U) != 0)
					{
						const uint32_t track_index2 = curr_group_track_index + 2;

						const uint8_t* scale_ptr = constant_data_scales;
						constant_data_scales += scale_sample_size;

						if (!writer.skip_track_scale(track_index2))
						{
							const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
							ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

							acl_impl::write_scale(writer, track_index2, scale, is_uniform_scale);
						}
					}

					if ((packed_group & 0x40U) != 0)
					{
						const uint32_t track_index3 = curr_group_track_index + 3;

						const uint8_t* scale_ptr = constant_data_scales;
						constant_data_scales += scale_sample_size;

						if (!writer.skip_track_scale(track_index3))
						{
							const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
							ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

							acl_impl::write_scale(writer, track_index3, scale, is_uniform_scale);
						}
					}
				}
			}
		}
#elif ACL_IMPL_STEP_CURRENT_VARIANT == 1 // 1: Hybrid unrolled/CTZ bit scan
		template<class track_writer_type>
		ACL_IMPL_DEBUG_FORCE_INLINE RTM_DISABLE_SECURITY_COOKIE_CHECK
		void step_unpack_constant_scales(
			const packed_sub_track_types* scale_sub_track_types,
			uint32_t last_entry_index,
			const uint8_t* constant_data_scales,
			bool is_uniform_scale,
			bool is_legacy_sub_track_types,
			track_writer_type& writer)
		{
			if (track_writer_type::skip_all_scales())
				return;

			// A uniform scale stores only its X component
			const uint32_t scale_sample_size = is_uniform_scale ? uint32_t(sizeof(float)) : uint32_t(sizeof(rtm::float3f));

			const packed_sub_track_types* scale_sub_track_types_last = scale_sub_track_types + last_entry_index;

			uint32_t track_index = 0;

			while (scale_sub_track_types <= scale_sub_track_types_last)
			{
				uint32_t sub_track_types = scale_sub_track_types->types;
				if (is_legacy_sub_track_types)
					sub_track_types = reverse_packed_sub_track_types(sub_track_types);

				// Mask out everything but constant sub-tracks, this way we can early out when we iterate
				// Use and_not(..) to load our sub-track types directly from memory on x64 with BMI
				uint32_t packed_entry = and_not(~0x55555555U, sub_track_types);

				// We have 2 bits per sub-track
				uint32_t curr_entry_track_index = track_index;
				track_index += 16;
				scale_sub_track_types++;

				const uint32_t num_set_bits = acl::count_set_bits(packed_entry);
				// 26 / 32 = 81.25%, we use half of that since we have 2 bits per sub-track
				if (num_set_bits >= 13)
				{
					// High density, use reference impl
					// Process 4 sub-tracks at a time
					while (packed_entry != 0)
					{
						// Requires that entries be packed LSB to MSB
						const uint32_t packed_group = packed_entry;
						const uint32_t curr_group_track_index = curr_entry_track_index;

						// Move to the next group
						packed_entry >>= 8U;
						curr_entry_track_index += 4;

						if ((packed_group & 0x01U) != 0)
						{
							const uint32_t track_index0 = curr_group_track_index + 0;

							const uint8_t* scale_ptr = constant_data_scales;
							constant_data_scales += scale_sample_size;

							if (!writer.skip_track_scale(track_index0))
							{
								const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
								ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

								acl_impl::write_scale(writer, track_index0, scale, is_uniform_scale);
							}
						}

						if ((packed_group & 0x04U) != 0)
						{
							const uint32_t track_index1 = curr_group_track_index + 1;

							const uint8_t* scale_ptr = constant_data_scales;
							constant_data_scales += scale_sample_size;

							if (!writer.skip_track_scale(track_index1))
							{
								const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
								ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

								acl_impl::write_scale(writer, track_index1, scale, is_uniform_scale);
							}
						}

						if ((packed_group & 0x10U) != 0)
						{
							const uint32_t track_index2 = curr_group_track_index + 2;

							const uint8_t* scale_ptr = constant_data_scales;
							constant_data_scales += scale_sample_size;

							if (!writer.skip_track_scale(track_index2))
							{
								const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
								ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

								acl_impl::write_scale(writer, track_index2, scale, is_uniform_scale);
							}
						}

						if ((packed_group & 0x40U) != 0)
						{
							const uint32_t track_index3 = curr_group_track_index + 3;

							const uint8_t* scale_ptr = constant_data_scales;
							constant_data_scales += scale_sample_size;

							if (!writer.skip_track_scale(track_index3))
							{
								const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
								ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

								acl_impl::write_scale(writer, track_index3, scale, is_uniform_scale);
							}
						}
					}
				}
				else
				{
					// Low density, use ctz impl
					while (packed_entry != 0)
					{
						// Requires that entries be packed LSB to MSB
						const uint32_t set_bit_index = acl::count_trailing_zeros(packed_entry);

						// Clear the lowest set bit
						packed_entry &= packed_entry - 1U;

						// We have 2 bits per sub-track
						const uint32_t curr_track_index = curr_entry_track_index + (set_bit_index / 2U);

						const uint8_t* scale_ptr = constant_data_scales;
						constant_data_scales += scale_sample_size;

						if (!writer.skip_track_scale(curr_track_index))
						{
							const rtm::vector4f scale = is_uniform_scale ? rtm::vector_broadcast(bit_cast<const float*>(scale_ptr)) : rtm::vector_load(scale_ptr);
							ACL_ASSERT(rtm::vector_is_finite3(scale), "Scale is not valid!");

							acl_impl::write_scale(writer, curr_track_index, scale, is_uniform_scale);
						}
					}
				}
			}
		}
#endif
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

#undef ACL_IMPL_STEP_CURRENT_VARIANT

ACL_IMPL_FILE_PRAGMA_POP
