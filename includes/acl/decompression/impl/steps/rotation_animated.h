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
#include "acl/core/impl/compiler_utils.h"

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
		template<class decompression_settings_type, class track_writer_type>
		ACL_IMPL_DEBUG_FORCE_INLINE RTM_DISABLE_SECURITY_COOKIE_CHECK
		void step_unpack_animated_rotations(
			const packed_sub_track_types* rotation_sub_track_types,
			uint32_t last_entry_index,
			const persistent_transform_decompression_context_v0& decomp_context,
			animated_track_cache_v0& animated_track_cache,
			bool is_legacy_sub_track_types,
			track_writer_type& writer)
		{
			if (track_writer_type::skip_all_rotations())
				return;

			const packed_sub_track_types* rotation_sub_track_types_last = rotation_sub_track_types + last_entry_index;

			const sample_rounding_policy rounding_policy = decomp_context.get_rounding_policy();

			uint32_t track_index = 0;

			while (rotation_sub_track_types <= rotation_sub_track_types_last)
			{
				uint32_t sub_track_types = rotation_sub_track_types->types;
				if (is_legacy_sub_track_types)
					sub_track_types = reverse_packed_sub_track_types(sub_track_types);

				// Mask out everything but animated sub-tracks, this way we can early out when we iterate
				// Use and_not(..) to load our sub-track types directly from memory on x64 with BMI
				uint32_t packed_entry = and_not(~0xAAAAAAAAU, sub_track_types);

				uint32_t curr_entry_track_index = track_index;

				// We might early out below, always skip 16 tracks
				track_index += 16;
				rotation_sub_track_types++;

				// Process 4 sub-tracks at a time
				while (packed_entry != 0)
				{
					const uint32_t packed_group = packed_entry;
					const uint32_t curr_group_track_index = curr_entry_track_index;

					// Move to the next group
					packed_entry >>= 8U;
					curr_entry_track_index += 4;

					if ((packed_group & 0xAAU) == 0)
						continue;	// This group contains no animated sub-tracks, skip it

					// Unpack our next 4 tracks
					if (animated_track_cache.should_unpack_rotation_group())
						animated_track_cache.unpack_rotation_group<decompression_settings_type>(decomp_context);

					if ((packed_group & 0x02U) != 0)
					{
						const uint32_t track_index0 = curr_group_track_index + 0;

						// We need the true rounding policy to be statically known when per track rounding is not supported
						// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
						// and rounding has already been performed for us.
						const sample_rounding_policy rounding_policy_ =
							decompression_settings_type::is_per_track_rounding_supported() ?
							writer.get_rounding_policy(rounding_policy, track_index0) :
							sample_rounding_policy::none;

						ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

						const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

						ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
						ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

						if (!writer.skip_track_rotation(track_index0))
							writer.write_rotation(track_index0, rotation);
					}

					if ((packed_group & 0x08U) != 0)
					{
						const uint32_t track_index1 = curr_group_track_index + 1;

						// We need the true rounding policy to be statically known when per track rounding is not supported
						// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
						// and rounding has already been performed for us.
						const sample_rounding_policy rounding_policy_ =
							decompression_settings_type::is_per_track_rounding_supported() ?
							writer.get_rounding_policy(rounding_policy, track_index1) :
							sample_rounding_policy::none;

						ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

						const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

						ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
						ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

						if (!writer.skip_track_rotation(track_index1))
							writer.write_rotation(track_index1, rotation);
					}

					if ((packed_group & 0x20U) != 0)
					{
						const uint32_t track_index2 = curr_group_track_index + 2;

						// We need the true rounding policy to be statically known when per track rounding is not supported
						// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
						// and rounding has already been performed for us.
						const sample_rounding_policy rounding_policy_ =
							decompression_settings_type::is_per_track_rounding_supported() ?
							writer.get_rounding_policy(rounding_policy, track_index2) :
							sample_rounding_policy::none;

						ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

						const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

						ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
						ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

						if (!writer.skip_track_rotation(track_index2))
							writer.write_rotation(track_index2, rotation);
					}

					if ((packed_group & 0x80U) != 0)
					{
						const uint32_t track_index3 = curr_group_track_index + 3;

						// We need the true rounding policy to be statically known when per track rounding is not supported
						// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
						// and rounding has already been performed for us.
						const sample_rounding_policy rounding_policy_ =
							decompression_settings_type::is_per_track_rounding_supported() ?
							writer.get_rounding_policy(rounding_policy, track_index3) :
							sample_rounding_policy::none;

						ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

						const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

						ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
						ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

						if (!writer.skip_track_rotation(track_index3))
							writer.write_rotation(track_index3, rotation);
					}
				}
			}
		}
#elif ACL_IMPL_STEP_CURRENT_VARIANT == 1 // 1: Hybrid unrolled/CTZ bit scan
		template<class decompression_settings_type, class track_writer_type>
		ACL_IMPL_DEBUG_FORCE_INLINE RTM_DISABLE_SECURITY_COOKIE_CHECK
		void step_unpack_animated_rotations(
			const packed_sub_track_types* rotation_sub_track_types,
			uint32_t last_entry_index,
			const persistent_transform_decompression_context_v0& decomp_context,
			animated_track_cache_v0& animated_track_cache,
			bool is_legacy_sub_track_types,
			track_writer_type& writer)
		{
			if (track_writer_type::skip_all_rotations())
				return;

			const packed_sub_track_types* rotation_sub_track_types_last = rotation_sub_track_types + last_entry_index;

			const sample_rounding_policy rounding_policy = decomp_context.get_rounding_policy();

			uint32_t track_index = 0;

			while (rotation_sub_track_types <= rotation_sub_track_types_last)
			{
				uint32_t sub_track_types = rotation_sub_track_types->types;
				if (is_legacy_sub_track_types)
					sub_track_types = reverse_packed_sub_track_types(sub_track_types);

				// Mask out everything but animated sub-tracks, this way we can early out when we iterate
				// Use and_not(..) to load our sub-track types directly from memory on x64 with BMI
				uint32_t packed_entry = and_not(~0xAAAAAAAAU, sub_track_types);

				// We might early out below, always skip 16 tracks
				uint32_t curr_entry_track_index = track_index;
				track_index += 16;
				rotation_sub_track_types++;

				const uint32_t num_set_bits = acl::count_set_bits(packed_entry);
				// 26 / 32 = 81.25%, we use half of that since we have 2 bits per sub-track
				if (num_set_bits >= 13)
				{
					// Process 4 sub-tracks at a time
					while (packed_entry != 0)
					{
						const uint32_t packed_group = packed_entry;
						const uint32_t curr_group_track_index = curr_entry_track_index;

						// Move to the next group
						packed_entry >>= 8U;
						curr_entry_track_index += 4;

						// Unpack our next 4 tracks
						if (animated_track_cache.should_unpack_rotation_group())
							animated_track_cache.unpack_rotation_group<decompression_settings_type>(decomp_context);

						if ((packed_group & 0x02U) != 0)
						{
							const uint32_t track_index0 = curr_group_track_index + 0;

							// We need the true rounding policy to be statically known when per track rounding is not supported
							// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
							// and rounding has already been performed for us.
							const sample_rounding_policy rounding_policy_ =
								decompression_settings_type::is_per_track_rounding_supported() ?
								writer.get_rounding_policy(rounding_policy, track_index0) :
								sample_rounding_policy::none;

							ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

							const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

							ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
							ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

							if (!writer.skip_track_rotation(track_index0))
								writer.write_rotation(track_index0, rotation);
						}

						if ((packed_group & 0x08U) != 0)
						{
							const uint32_t track_index1 = curr_group_track_index + 1;

							// We need the true rounding policy to be statically known when per track rounding is not supported
							// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
							// and rounding has already been performed for us.
							const sample_rounding_policy rounding_policy_ =
								decompression_settings_type::is_per_track_rounding_supported() ?
								writer.get_rounding_policy(rounding_policy, track_index1) :
								sample_rounding_policy::none;

							ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

							const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

							ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
							ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

							if (!writer.skip_track_rotation(track_index1))
								writer.write_rotation(track_index1, rotation);
						}

						if ((packed_group & 0x20U) != 0)
						{
							const uint32_t track_index2 = curr_group_track_index + 2;

							// We need the true rounding policy to be statically known when per track rounding is not supported
							// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
							// and rounding has already been performed for us.
							const sample_rounding_policy rounding_policy_ =
								decompression_settings_type::is_per_track_rounding_supported() ?
								writer.get_rounding_policy(rounding_policy, track_index2) :
								sample_rounding_policy::none;

							ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

							const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

							ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
							ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

							if (!writer.skip_track_rotation(track_index2))
								writer.write_rotation(track_index2, rotation);
						}

						if ((packed_group & 0x80U) != 0)
						{
							const uint32_t track_index3 = curr_group_track_index + 3;

							// We need the true rounding policy to be statically known when per track rounding is not supported
							// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
							// and rounding has already been performed for us.
							const sample_rounding_policy rounding_policy_ =
								decompression_settings_type::is_per_track_rounding_supported() ?
								writer.get_rounding_policy(rounding_policy, track_index3) :
								sample_rounding_policy::none;

							ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

							const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

							ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
							ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

							if (!writer.skip_track_rotation(track_index3))
								writer.write_rotation(track_index3, rotation);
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

						// Unpack our next 4 tracks when the cache needs them
						if (animated_track_cache.should_unpack_rotation_group())
							animated_track_cache.unpack_rotation_group<decompression_settings_type>(decomp_context);

						// We need the true rounding policy to be statically known when per track rounding is not supported
						// When it isn't supported, we always use 'none' since the interpolation alpha was properly calculated
						// and rounding has already been performed for us.
						const sample_rounding_policy rounding_policy_ =
							decompression_settings_type::is_per_track_rounding_supported() ?
							writer.get_rounding_policy(rounding_policy, curr_track_index) :
							sample_rounding_policy::none;

						ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

						const rtm::quatf& rotation = animated_track_cache.consume_rotation(rounding_policy_);

						ACL_ASSERT(rtm::quat_is_finite(rotation), "Rotation is not valid!");
						ACL_ASSERT(rtm::quat_is_normalized(rotation), "Rotation is not normalized!");

						if (!writer.skip_track_rotation(curr_track_index))
							writer.write_rotation(curr_track_index, rotation);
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
