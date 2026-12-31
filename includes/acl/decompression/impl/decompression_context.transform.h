#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2020 Nicholas Frechette & Animation Compression Library contributors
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
#include "acl/core/bitset.h"
#include "acl/core/compressed_tracks.h"
#include "acl/core/compressed_tracks_version.h"
#include "acl/core/range_reduction_types.h"
#include "acl/core/track_formats.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/decompression/database/impl/database_context.h"

#include <cstddef>
#include <cstdint>

ACL_IMPL_FILE_PRAGMA_PUSH

#if defined(RTM_COMPILER_MSVC)
	#pragma warning(push)
	// warning C26495: Variable '...' is uninitialized. Always initialize a member variable (type.6).
	// We explicitly control initialization
	#pragma warning(disable : 26495)
#endif

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		struct persistent_transform_decompression_context_v0
		{
			// Clip related data												//   offsets
			// Only member used to detect if we are initialized, must be first
			const compressed_tracks* tracks = nullptr;							//   0 |   0

			// Database context, optional
			const database_context_v0* db = nullptr;							//   4 |   8

			// Cached hashes of the bound compressed track and database instances
			uint32_t tracks_hash = 0;											//   8 |  16
			uint32_t db_hash = 0;												//  12 |  20

			// Only used when the wrap loop policy isn't supported
			double clip_duration = 0.0;											//  16 |  24

			// Cached sample rate to avoid dividing the rational header on each seek
			double sample_rate = 0.0;											//  24 |  32

			// Seeking related data
			double sample_time = 0.0;											//  32 |  40

			rotation_format8 rotation_format = rotation_format8::quatf_full;	//  40 |  48
			vector_format8 translation_format = vector_format8::vector3f_full;	//  41 |  49
			vector_format8 scale_format = vector_format8::vector3f_full;		//  42 |  50

			uint8_t has_scale = 0;												//  43 |  51
			uint8_t has_segments = 0;											//  44 |  52

			uint8_t looping_policy = 0;											//  45 |  53
			uint8_t requested_rounding_policy = 0;								//  46 |  54
			uint8_t effective_rounding_policy = 0;								//  47 |  55
			uint8_t uses_single_segment = 0;									//  48 |  56

			uint8_t padding0[sizeof(void*) == 4 ? 35 : 3] = { 0 };				//  49 |  57

			float interpolation_alpha = 0.0F;									//  84 |  60

			// Offsets in bytes relative to the 'tracks' pointer
			ptr_offset32<segment_header> segment_offsets[2];					//  88 |  64

			const uint8_t* format_per_track_data[2] = { nullptr };				//  96 |  72
			const uint8_t* segment_range_data[2] = { nullptr };					// 104 |  88
			const uint8_t* animated_track_data[2] = { nullptr };				// 112 | 104

			// Offsets in bits relative to the 'animated_track_data' pointers
			uint32_t key_frame_bit_offsets[2] = { 0 };							// 120 | 120

			//														Total size:	   128 | 128

			//////////////////////////////////////////////////////////////////////////

			const compressed_tracks* get_compressed_tracks() const { return tracks; }
			compressed_tracks_version16 get_version() const { return tracks->get_version(); }
			sample_looping_policy get_looping_policy() const { return static_cast<sample_looping_policy>(looping_policy); }
			sample_rounding_policy get_rounding_policy() const { return static_cast<sample_rounding_policy>(effective_rounding_policy); }
			bool is_initialized() const { return tracks != nullptr; }
			void reset()
			{
				// Just reset the tracks pointer, this will mark us as no longer initialized indicating everything is stale
				tracks = nullptr;
			}
		};

		static_assert(sizeof(persistent_transform_decompression_context_v0) == 128, "Unexpected size");
		static_assert(offsetof(persistent_transform_decompression_context_v0, tracks) == 0, "tracks pointer needs to be the first member");

		// Wraps decompression_settings to pin whether the compressed tracks use the v1 (v02_03_99_0+) format.
		// Forwards members instead of inheriting so callers can mark their settings struct 'final'.
		template<class decompression_settings_type, bool is_v1>
		struct version_decompression_settings_adapter
		{
			using database_settings_type = typename decompression_settings_type::database_settings_type;

			static constexpr bool clamp_sample_time() { return decompression_settings_type::clamp_sample_time(); }
			static constexpr bool is_track_type_supported(track_type8 type) { return decompression_settings_type::is_track_type_supported(type); }
			static constexpr bool disable_fp_exeptions() { return decompression_settings_type::disable_fp_exeptions(); }
			static constexpr compressed_tracks_version16 version_supported() { return decompression_settings_type::version_supported(); }
			static constexpr bool skip_initialize_safety_checks() { return decompression_settings_type::skip_initialize_safety_checks(); }
			static constexpr bool is_wrapping_supported() { return decompression_settings_type::is_wrapping_supported(); }
			static constexpr bool is_per_track_rounding_supported() { return decompression_settings_type::is_per_track_rounding_supported(); }
			static constexpr bool is_rotation_format_supported(rotation_format8 format) { return decompression_settings_type::is_rotation_format_supported(format); }
			static constexpr bool is_translation_format_supported(vector_format8 format) { return decompression_settings_type::is_translation_format_supported(format); }
			static constexpr bool is_scale_format_supported(vector_format8 format) { return decompression_settings_type::is_scale_format_supported(format); }
			static constexpr bool normalize_rotations() { return decompression_settings_type::normalize_rotations(); }
			static constexpr rotation_normalization_policy_t get_rotation_normalization_policy() { return decompression_settings_type::get_rotation_normalization_policy(); }
			static constexpr bool are_extended_samples_supported() { return decompression_settings_type::are_extended_samples_supported(); }
			static constexpr bool is_format_v1() { return is_v1; }
		};

		// We use adapters to wrap the decompression_settings
		// This allows us to re-use the code for skipping and decompressing Vector3 samples
		// Code generation will generate specialized code for each specialization
		template<class decompression_settings_type>
		struct translation_decompression_settings_adapter
		{
			// Forward to our decompression settings
			static constexpr range_reduction_flags8 get_range_reduction_flag() { return range_reduction_flags8::translations; }
			static constexpr vector_format8 get_vector_format(const persistent_transform_decompression_context_v0& context) { return context.translation_format; }
			static constexpr bool is_vector_format_supported(vector_format8 format) { return decompression_settings_type::is_translation_format_supported(format); }
			static constexpr bool is_per_track_rounding_supported() { return decompression_settings_type::is_per_track_rounding_supported(); }
			static constexpr compressed_tracks_version16 version_supported() { return decompression_settings_type::version_supported(); }
			static constexpr bool is_format_v1() { return decompression_settings_type::is_format_v1(); }
		};

		template<class decompression_settings_type>
		struct scale_decompression_settings_adapter
		{
			// Forward to our decompression settings
			static constexpr range_reduction_flags8 get_range_reduction_flag() { return range_reduction_flags8::scales; }
			static constexpr vector_format8 get_vector_format(const persistent_transform_decompression_context_v0& context) { return context.scale_format; }
			static constexpr bool is_vector_format_supported(vector_format8 format) { return decompression_settings_type::is_scale_format_supported(format); }
			static constexpr bool is_per_track_rounding_supported() { return decompression_settings_type::is_per_track_rounding_supported(); }
			static constexpr compressed_tracks_version16 version_supported() { return decompression_settings_type::version_supported(); }
			static constexpr bool is_format_v1() { return decompression_settings_type::is_format_v1(); }
		};

		// Returns the statically known number of rotation formats supported by the decompression settings
		template<class decompression_settings_type>
		constexpr int32_t num_supported_rotation_formats()
		{
			return int32_t(decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_full))
				+ int32_t(decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_w_full))
				+ int32_t(decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_w_variable))
				+ int32_t(decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_largest_full))
				+ int32_t(decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_largest_variable));
		}

		// Returns the statically known rotation format supported if we only support one, otherwise we return the input value
		// which might not be known statically
		template<class decompression_settings_type>
		constexpr rotation_format8 get_rotation_format(rotation_format8 format)
		{
			return num_supported_rotation_formats<decompression_settings_type>() > 1
				// More than one format is supported, return the input value, whatever it may be
				? format
				// Only one format is supported, figure out statically which one it is and return it
				: (decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_full) ? rotation_format8::quatf_full
					: (decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_w_full) ? rotation_format8::quatf_drop_w_full
						: (decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_w_variable) ? rotation_format8::quatf_drop_w_variable
							: (decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_largest_full) ? rotation_format8::quatf_drop_largest_full
								: rotation_format8::quatf_drop_largest_variable))));
		}

		// Returns true if the rotation format stores three components with a variable bit rate and the decompression settings support it
		template<class decompression_settings_type>
		constexpr bool is_rotation_format_variable_supported(rotation_format8 format)
		{
			return (format == rotation_format8::quatf_drop_w_variable && decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_w_variable))
				|| (format == rotation_format8::quatf_drop_largest_variable && decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_largest_variable));
		}

		// Returns true if the rotation format is quatf_drop_largest_variable and the decompression settings support it
		// Bits [5, 6] of the per sub-track metadata of each segment hold the index of the dropped component
		template<class decompression_settings_type>
		constexpr bool is_rotation_format_drop_largest_variable_supported(rotation_format8 format)
		{
			return format == rotation_format8::quatf_drop_largest_variable && decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_largest_variable);
		}

		// Returns true if the rotation format is quatf_drop_largest_full and the decompression settings support it
		// Bit 30 of [x] and [y] of each sample holds the index of the dropped component
		template<class decompression_settings_type>
		constexpr bool is_rotation_format_drop_largest_full_supported(rotation_format8 format)
		{
			return format == rotation_format8::quatf_drop_largest_full && decompression_settings_type::is_rotation_format_supported(rotation_format8::quatf_drop_largest_full);
		}

		// Returns true if the rotation format drops one component and the decompression settings support it
		// The constant rotations hold the index of the dropped component in bit 30 of [x] and [y]
		template<class decompression_settings_type>
		constexpr bool is_rotation_format_drop_largest_supported(rotation_format8 format)
		{
			return is_rotation_format_drop_largest_variable_supported<decompression_settings_type>(format) || is_rotation_format_drop_largest_full_supported<decompression_settings_type>(format);
		}

		// Returns the statically known number of vector formats supported by the decompression settings
		template<class decompression_settings_adapter_type>
		constexpr int32_t num_supported_vector_formats()
		{
			return int32_t(decompression_settings_adapter_type::is_vector_format_supported(vector_format8::vector3f_full))
				+ int32_t(decompression_settings_adapter_type::is_vector_format_supported(vector_format8::vector3f_variable));
		}

		// Returns the statically known vector format supported if we only support one, otherwise we return the input value
		// which might not be known statically
		template<class decompression_settings_adapter_type>
		constexpr vector_format8 get_vector_format(vector_format8 format)
		{
			return num_supported_vector_formats<decompression_settings_adapter_type>() > 1
				// More than one format is supported, return the input value, whatever it may be
				? format
				// Only one format is supported, figure out statically which one it is and return it
				: (decompression_settings_adapter_type::is_vector_format_supported(vector_format8::vector3f_full) ? vector_format8::vector3f_full
					: vector_format8::vector3f_variable);
		}

		// Returns whether or not we should interpolate our samples
		// If we support more than one format, we'll assume that we always need to interpolate
		// and if we support only the raw format, we'll check if we need to based on the interpolation alpha
		template<class decompression_settings_type>
		constexpr bool should_interpolate_samples(rotation_format8 format, float interpolation_alpha)
		{
			return num_supported_rotation_formats<decompression_settings_type>() > 1
				// More than one format is supported, always interpolate
				? true
				// If our format is raw, only interpolate if our alpha isn't <= 0.0 or >= 1.0
				// otherwise we always interpolate
				: format == rotation_format8::quatf_full ? (interpolation_alpha > 0.0F && interpolation_alpha < 1.0F) : true;
		}

		template<class decompression_settings_type>
		constexpr compressed_tracks_version16 get_version(compressed_tracks_version16 version)
		{
			return decompression_settings_type::version_supported() == compressed_tracks_version16::any ? version : decompression_settings_type::version_supported();
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

#if defined(RTM_COMPILER_MSVC)
	#pragma warning(pop)
#endif

ACL_IMPL_FILE_PRAGMA_POP
