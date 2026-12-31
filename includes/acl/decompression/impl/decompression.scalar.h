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
#include "acl/core/compressed_tracks.h"
#include "acl/core/compressed_tracks_version.h"
#include "acl/core/interpolation_utils.h"
#include "acl/core/track_writer.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/core/impl/variable_bit_rates.h"
#include "acl/decompression/database/database.h"
#include "acl/math/scalar_packing.h"
#include "acl/math/vector4_packing.h"

#include <rtm/scalard.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <type_traits>

ACL_IMPL_FILE_PRAGMA_PUSH

#if defined(RTM_COMPILER_MSVC)
	#pragma warning(push)
	// warning C26451: Arithmetic overflow: Using operator '*' on a 4 byte value and then casting the result to a 8 byte value. Cast the value to the wider type before calling operator '*' to avoid overflow (io.2).
	// We can't overflow because compressed clips cannot contain more than 4 GB worth of data
	#pragma warning(disable : 26451)
#endif

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		struct persistent_scalar_decompression_context_v0
		{
			// Clip related data											//   offsets
			// Only member used to detect if we are initialized, must be first
			const compressed_tracks* tracks = nullptr;						//   0 |   0

			// Cached hash of the bound compressed track instance
			uint32_t tracks_hash = 0;										//   4 |   8

			uint8_t looping_policy = 0;										//   8 |  12
			uint8_t rounding_policy = 0;									//   9 |  13

			uint8_t padding0[sizeof(void*) == 4 ? 6 : 2] = { 0 };			//  10 |  14

			// Only used when the wrap loop policy isn't supported
			double duration = 0.0;											//  16 |  16

			// Cached sample rate to avoid dividing the rational header on each seek
			double sample_rate = 0.0;										//  24 |  24

			// Seeking related data
			double sample_time = 0.0;										//  32 |  32

			uint32_t key_frame_bit_offsets[2] = { 0 };						//  40 |  40	// Variable quantization

			float interpolation_alpha = 0.0F;								//  48 |  48
			float constant_interpolation_alpha = 0.0F;						//  52 |  52

			uint8_t padding_tail[8] = { 0 };								//  56 |  56

			//													Total size:	    64 |  64

			//////////////////////////////////////////////////////////////////////////

			const compressed_tracks* get_compressed_tracks() const { return tracks; }
			compressed_tracks_version16 get_version() const { return tracks->get_version(); }
			sample_looping_policy get_looping_policy() const { return static_cast<sample_looping_policy>(looping_policy); }
			sample_rounding_policy get_rounding_policy() const { return static_cast<sample_rounding_policy>(rounding_policy); }
			bool is_initialized() const { return tracks != nullptr; }
			void reset()
			{
				// Just reset the tracks pointer, this will mark us as no longer initialized indicating everything is stale
				tracks = nullptr;
			}
		};

		static_assert(sizeof(persistent_scalar_decompression_context_v0) == 64, "Unexpected size");
		static_assert(offsetof(persistent_scalar_decompression_context_v0, tracks) == 0, "tracks pointer needs to be the first member");

		template<class decompression_settings_type, class database_settings_type>
		inline bool initialize_v0(persistent_scalar_decompression_context_v0& context, const compressed_tracks& tracks, const database_context<database_settings_type>* database)
		{
			ACL_ASSERT(tracks.get_algorithm_type() == algorithm_type8::uniformly_sampled, "Invalid algorithm type [" ACL_ASSERT_STRING_FORMAT_SPECIFIER "], expected [" ACL_ASSERT_STRING_FORMAT_SPECIFIER "]", get_algorithm_name(tracks.get_algorithm_type()), get_algorithm_name(algorithm_type8::uniformly_sampled));

			if (database != nullptr)
				return false;	// Database decompression is not supported for scalar tracks

			if (!decompression_settings_type::skip_initialize_safety_checks())
			{
				if (!decompression_settings_type::are_extended_samples_supported())
				{
					const acl_impl::tracks_header_t& header = acl_impl::get_tracks_header(tracks);

					const bool has_extended_samples = header.get_has_extended_samples();
					ACL_ASSERT(!has_extended_samples, "Compressed tracks contain extended samples but support is disabled in the decompression context");
					if (has_extended_samples)
						return false;
				}
			}

			context.tracks = &tracks;
			context.tracks_hash = tracks.get_hash();
			context.sample_rate = tracks.get_sample_rate();
			context.sample_time = -1.0;

			if (decompression_settings_type::is_wrapping_supported())
			{
				context.duration = tracks.get_finite_duration();
				context.looping_policy = static_cast<uint8_t>(tracks.get_looping_policy());
			}
			else
			{
				context.duration = tracks.get_finite_duration(sample_looping_policy::clamp);
				context.looping_policy = static_cast<uint8_t>(sample_looping_policy::clamp);
			}

			return true;
		}

		template<class decompression_settings_type, class database_settings_type>
		inline bool relocated_v0(persistent_scalar_decompression_context_v0& context, const compressed_tracks& tracks, const database_context<database_settings_type>* database)
		{
			if (context.tracks_hash != tracks.get_hash())
				return false;	// Hash is different, this instance did not relocate, it is different

			if (database != nullptr)
				return false;	// Database decompression is not supported for scalar tracks

			// The instances are identical and might have relocated, update our metadata
			context.tracks = &tracks;

			// Reset the sample time to force seek() to be called again.
			context.sample_time = -1.0;

			return true;
		}

		template<class decompression_settings_type>
		inline bool is_bound_to_v0(const persistent_scalar_decompression_context_v0& context, const compressed_tracks& tracks)
		{
			if (context.tracks != &tracks)
				return false;	// Different pointer, no guarantees

			if (context.tracks_hash != tracks.get_hash())
				return false;	// Different hash

			// Must be bound to it!
			return true;
		}

		template<class decompression_settings_type>
		inline bool is_bound_to_v0(const persistent_scalar_decompression_context_v0& context, const compressed_database& database)
		{
			// Database decompression is not supported for scalar tracks
			(void)context;
			(void)database;
			return false;
		}

		template<class decompression_settings_type>
		inline void set_looping_policy_v0(persistent_scalar_decompression_context_v0& context, sample_looping_policy policy)
		{
			if (!decompression_settings_type::is_wrapping_supported())
				return;	// Only clamping is supported

			if (policy == sample_looping_policy::as_compressed)
				policy = context.tracks->get_looping_policy();

			const sample_looping_policy current_policy = static_cast<sample_looping_policy>(context.looping_policy);
			if (current_policy != policy)
			{
				// Policy changed
				context.duration = context.tracks->get_finite_duration(policy);
				context.looping_policy = static_cast<uint8_t>(policy);
			}
		}

		template<class decompression_settings_type>
		inline void seek_v0(persistent_scalar_decompression_context_v0& context, double sample_time, sample_rounding_policy rounding_policy)
		{
			const acl_impl::tracks_header_t& header = acl_impl::get_tracks_header(*context.tracks);
			const uint32_t num_samples = header.get_num_samples();
			if (num_samples == 0)
				return;	// Empty track list

			// Clamp for safety, the caller should normally handle this but in practice, it often isn't the case
			if (decompression_settings_type::clamp_sample_time())
				sample_time = rtm::scalar_clamp(sample_time, 0.0, context.duration);

			if (context.sample_time == sample_time && context.get_rounding_policy() == rounding_policy)
				return;

			context.sample_time = sample_time;

			// If the wrap looping policy isn't supported, use our statically known value
			const sample_looping_policy looping_policy_ = decompression_settings_type::is_wrapping_supported() ? static_cast<sample_looping_policy>(context.looping_policy) : sample_looping_policy::clamp;

			uint32_t key_frame0;
			uint32_t key_frame1;
			find_linear_interpolation_samples_with_sample_rate(num_samples, context.sample_rate, sample_time, rounding_policy, looping_policy_, key_frame0, key_frame1, context.interpolation_alpha);

			if (decompression_settings_type::are_extended_samples_supported() && header.get_has_extended_samples())
				context.constant_interpolation_alpha = acl_impl::find_constant_interpolation_alpha(context.interpolation_alpha, rounding_policy);

			context.rounding_policy = static_cast<uint8_t>(rounding_policy);

			const acl_impl::scalar_tracks_header& scalars_header = acl_impl::get_scalar_tracks_header(*context.tracks);

			context.key_frame_bit_offsets[0] = key_frame0 * scalars_header.num_bits_per_frame;
			context.key_frame_bit_offsets[1] = key_frame1 * scalars_header.num_bits_per_frame;
		}

		inline sample_interpolator_t unpack_sample_interpolator_be(const uint8_t* packed_data, uint32_t bit_offset)
		{
			const uint32_t byte_offset = bit_offset / 8U;
			uint32_t packed_u32 = unaligned_load<uint32_t>(packed_data + byte_offset);
			packed_u32 = byte_swap(packed_u32);

			constexpr uint32_t num_bits = k_num_sample_interpolator_bits;
			constexpr uint32_t interpolator_mask = (1U << num_bits) - 1U;
			constexpr uint32_t bit_shift = 32U - num_bits;
			const uint32_t interpolator = (packed_u32 >> (bit_shift - (bit_offset % 8U))) & interpolator_mask;
			return static_cast<sample_interpolator_t>(interpolator);
		}

		inline sample_interpolator_t unpack_sample_interpolator_le(const uint8_t* packed_data, uint32_t bit_offset)
		{
			const uint32_t byte_offset = bit_offset / 8U;
			const uint32_t packed_u32 = unaligned_load<uint32_t>(packed_data + byte_offset);

			constexpr uint32_t num_bits = k_num_sample_interpolator_bits;
			constexpr uint32_t interpolator_mask = (1U << num_bits) - 1U;
			const uint32_t interpolator = (packed_u32 >> (bit_offset % 8U)) & interpolator_mask;
			return static_cast<sample_interpolator_t>(interpolator);
		}

		template<bool is_v1>
		inline sample_interpolator_t unpack_sample_interpolator(const uint8_t* packed_data, uint32_t bit_offset)
		{
			if (static_condition<is_v1>::test())
				return unpack_sample_interpolator_le(packed_data, bit_offset);
			else
				return unpack_sample_interpolator_be(packed_data, bit_offset);
		}

		// Returns the interpolator of a sample of compressed scalar tracks.
		// The track index is the output index of the track.
		inline sample_interpolator_t get_compressed_sample_interpolator(const compressed_tracks& tracks, uint32_t track_index, uint32_t sample_index)
		{
			const tracks_header_t& header = get_tracks_header(tracks);
			ACL_ASSERT(track_index < header.get_num_tracks(), "Invalid track index");
			ACL_ASSERT(sample_index < header.get_num_samples(), "Invalid sample index");

			const scalar_tracks_header& scalars_header = get_scalar_tracks_header(tracks);
			const track_metadata* per_track_metadata = scalars_header.get_track_metadata();

			switch (per_track_metadata[track_index].get_sample_interpolation_mode())
			{
			case sample_interpolation_mode_t::linear:	return sample_interpolator_t::linear;
			case sample_interpolation_mode_t::constant:	return sample_interpolator_t::constant;
			case sample_interpolation_mode_t::mixed:
			default:									break;
			}

			// Each sample stores its interpolator before its value, find where the track starts in the frame
			const uint8_t* num_bits_at_bit_rate = tracks.get_version() == compressed_tracks_version16::v02_00_00 ? k_bit_rate_num_bits_v0 : k_bit_rate_num_bits;
			const uint32_t num_element_components = get_track_num_sample_elements(header.get_track_type());

			uint32_t track_bit_offset = 0;
			for (uint32_t scan_track_index = 0; scan_track_index < track_index; ++scan_track_index)
			{
				const track_metadata& metadata = per_track_metadata[scan_track_index];
				const uint32_t num_bits_per_component = num_bits_at_bit_rate[metadata.get_bit_rate()];
				const bool has_sample_interpolators = metadata.get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed;

				track_bit_offset += num_bits_per_component * num_element_components;
				track_bit_offset += has_sample_interpolators && num_bits_per_component != 0 ? k_num_sample_interpolator_bits : 0;
			}

			const uint32_t bit_offset = (sample_index * scalars_header.num_bits_per_frame) + track_bit_offset;
			if (tracks.get_version() >= compressed_tracks_version16::v02_03_99_0)
				return unpack_sample_interpolator_le(scalars_header.get_track_animated_values(), bit_offset);
			else
				return unpack_sample_interpolator_be(scalars_header.get_track_animated_values(), bit_offset);
		}

		template<class decompression_settings_type, bool is_v1, class track_writer_type>
		inline void decompress_tracks_impl(const persistent_scalar_decompression_context_v0& context, track_writer_type& writer)
		{
			const acl_impl::tracks_header_t& header = acl_impl::get_tracks_header(*context.tracks);
			const uint32_t num_tracks = header.get_num_tracks();
			if (num_tracks == 0)
				return;	// Empty track list

			ACL_ASSERT(context.sample_time >= 0.0, "Context not set to a valid sample time");
			if (context.sample_time < 0.0)
				return;	// Invalid sample time, we didn't seek yet

			// Due to the SIMD operations, we sometimes overflow in the SIMD lanes not used.
			// Disable floating point exceptions to avoid issues.
			fp_environment fp_env;
			if (decompression_settings_type::disable_fp_exeptions())
				disable_fp_exceptions(fp_env);

			const acl_impl::scalar_tracks_header& scalars_header = acl_impl::get_scalar_tracks_header(*context.tracks);
			const rtm::scalarf interpolation_alpha = rtm::scalar_set(context.interpolation_alpha);
			const rtm::scalarf constant_interpolation_alpha = rtm::scalar_set(context.constant_interpolation_alpha);

			const sample_rounding_policy rounding_policy = static_cast<sample_rounding_policy>(context.rounding_policy);

			float interpolation_alpha_per_policy[k_num_sample_rounding_policies] = {};
			float constant_alpha_per_policy[k_num_sample_rounding_policies] = {};
			if (decompression_settings_type::is_per_track_rounding_supported())
			{
				const float alpha = context.interpolation_alpha;
				const float no_rounding_alpha = apply_rounding_policy(alpha, sample_rounding_policy::none);
				const float floor_alpha = apply_rounding_policy(alpha, sample_rounding_policy::floor);
				const float ceil_alpha = apply_rounding_policy(alpha, sample_rounding_policy::ceil);
				const float nearest_alpha = apply_rounding_policy(alpha, sample_rounding_policy::nearest);

				interpolation_alpha_per_policy[static_cast<int>(sample_rounding_policy::none)] = no_rounding_alpha;
				interpolation_alpha_per_policy[static_cast<int>(sample_rounding_policy::floor)] = floor_alpha;
				interpolation_alpha_per_policy[static_cast<int>(sample_rounding_policy::ceil)] = ceil_alpha;
				interpolation_alpha_per_policy[static_cast<int>(sample_rounding_policy::nearest)] = nearest_alpha;
				// We'll assert if we attempt to use this, but in case they are skipped/disabled, we interpolate
				interpolation_alpha_per_policy[static_cast<int>(sample_rounding_policy::per_track)] = no_rounding_alpha;

				if (decompression_settings_type::are_extended_samples_supported())
				{
					const float constant_none_alpha = context.constant_interpolation_alpha;
					constant_alpha_per_policy[static_cast<int>(sample_rounding_policy::none)] = constant_none_alpha;
					constant_alpha_per_policy[static_cast<int>(sample_rounding_policy::floor)] = floor_alpha;
					constant_alpha_per_policy[static_cast<int>(sample_rounding_policy::ceil)] = ceil_alpha;
					constant_alpha_per_policy[static_cast<int>(sample_rounding_policy::nearest)] = nearest_alpha;
					constant_alpha_per_policy[static_cast<int>(sample_rounding_policy::per_track)] = constant_none_alpha;
				}
			}

			const acl_impl::track_metadata* per_track_metadata = scalars_header.get_track_metadata();
			const float* constant_values = scalars_header.get_track_constant_values();
			const float* range_values = scalars_header.get_track_range_values();
			const uint8_t* animated_values = scalars_header.get_track_animated_values();

			// TODO: We always consume as many bits from both keyframes since every sample has the same size
			// when we don't use segments. We could compute the bit offset between both and only increment
			// the base offset within the loop
			uint32_t track_bit_offset0 = context.key_frame_bit_offsets[0];
			uint32_t track_bit_offset1 = context.key_frame_bit_offsets[1];

			const track_type8 track_type = header.get_track_type();

			const compressed_tracks_version16 version = context.get_version();
			const uint8_t* num_bits_at_bit_rate = static_condition<is_v1>::test()
				? k_bit_rate_num_bits
				: (version == compressed_tracks_version16::v02_00_00 ? k_bit_rate_num_bits_v0 : k_bit_rate_num_bits);

#if defined(ACL_HAS_ASSERT_CHECKS)
			const uint32_t max_bit_rate = static_condition<is_v1>::test()
				? uint32_t(sizeof(k_bit_rate_num_bits))
				: (version == compressed_tracks_version16::v02_00_00 ? uint32_t(sizeof(k_bit_rate_num_bits_v0)) : uint32_t(sizeof(k_bit_rate_num_bits)));
#endif
			(void)version;

			for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
			{
				const acl_impl::track_metadata& metadata = per_track_metadata[track_index];
				const uint32_t bit_rate = metadata.get_bit_rate();
				ACL_ASSERT(bit_rate < max_bit_rate, "Invalid bit rate: %u", bit_rate);
				const acl_impl::sample_interpolation_mode_t interpolation_mode = decompression_settings_type::are_extended_samples_supported() ? metadata.get_sample_interpolation_mode() : acl_impl::sample_interpolation_mode_t::linear;
				const bool has_sample_interpolators = interpolation_mode == acl_impl::sample_interpolation_mode_t::mixed;
				const sample_interpolator_t track_interpolator = interpolation_mode == acl_impl::sample_interpolation_mode_t::constant ? sample_interpolator_t::constant : sample_interpolator_t::linear;
				const uint32_t num_bits_per_component = num_bits_at_bit_rate[bit_rate];

				rtm::scalarf alpha = interpolation_alpha;
				rtm::scalarf constant_alpha = constant_interpolation_alpha;
				if (decompression_settings_type::is_per_track_rounding_supported())
				{
					const sample_rounding_policy rounding_policy_ = writer.get_rounding_policy(rounding_policy, track_index);
					ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

					alpha = rtm::scalar_set(interpolation_alpha_per_policy[static_cast<int>(rounding_policy_)]);
					if (decompression_settings_type::are_extended_samples_supported())
						constant_alpha = rtm::scalar_set(constant_alpha_per_policy[static_cast<int>(rounding_policy_)]);
				}

				if (track_type == track_type8::float1f && decompression_settings_type::is_track_type_supported(track_type8::float1f))
				{
					rtm::scalarf value;
					if (num_bits_per_component == 0)	// Constant bit rate
					{
						value = rtm::scalar_load_as_scalar(constant_values);
						constant_values += 1;
					}
					else
					{
						// By default, each sample of the track uses the same interpolator
						sample_interpolator_t interpolator = track_interpolator;
						if (has_sample_interpolators)
						{
							// Our first sample always dictates how we interpolate across to the next sample
							interpolator = unpack_sample_interpolator<is_v1>(animated_values, track_bit_offset0);
							track_bit_offset0 += k_num_sample_interpolator_bits;
							track_bit_offset1 += k_num_sample_interpolator_bits;
						}

						rtm::scalarf value0;
						rtm::scalarf value1;
						if (num_bits_per_component == 32)	// Raw bit rate
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_scalarf_32_unsafe_le(animated_values, track_bit_offset0);
								value1 = unpack_scalarf_32_unsafe_le(animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_scalarf_32_unsafe_be(animated_values, track_bit_offset0);
								value1 = unpack_scalarf_32_unsafe_be(animated_values, track_bit_offset1);
							}
						}
						else
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_scalarf_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_scalarf_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_scalarf_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_scalarf_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset1);
							}

							const rtm::scalarf range_min = rtm::scalar_load_as_scalar(range_values);
							const rtm::scalarf range_extent = rtm::scalar_load_as_scalar(range_values + 1);
							value0 = rtm::scalar_mul_add(value0, range_extent, range_min);
							value1 = rtm::scalar_mul_add(value1, range_extent, range_min);
							range_values += 2;
						}

						value = rtm::scalar_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_alpha : alpha);

						const uint32_t num_sample_bits = num_bits_per_component;
						track_bit_offset0 += num_sample_bits;
						track_bit_offset1 += num_sample_bits;
					}

					if (!writer.skip_track_float1(track_index))
						writer.write_float1(track_index, value);
				}
				else if (track_type == track_type8::float2f && decompression_settings_type::is_track_type_supported(track_type8::float2f))
				{
					rtm::vector4f value;
					if (num_bits_per_component == 0)	// Constant bit rate
					{
						value = rtm::vector_load(constant_values);
						constant_values += 2;
					}
					else
					{
						// By default, each sample of the track uses the same interpolator
						sample_interpolator_t interpolator = track_interpolator;
						if (has_sample_interpolators)
						{
							// Our first sample always dictates how we interpolate across to the next sample
							interpolator = unpack_sample_interpolator<is_v1>(animated_values, track_bit_offset0);
							track_bit_offset0 += k_num_sample_interpolator_bits;
							track_bit_offset1 += k_num_sample_interpolator_bits;
						}

						rtm::vector4f value0;
						rtm::vector4f value1;
						if (num_bits_per_component == 32)	// Raw bit rate
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector2_64_unsafe_le(animated_values, track_bit_offset0);
								value1 = unpack_vector2_64_unsafe_le(animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector2_64_unsafe_be(animated_values, track_bit_offset0);
								value1 = unpack_vector2_64_unsafe_be(animated_values, track_bit_offset1);
							}
						}
						else
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector2_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector2_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector2_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector2_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset1);
							}

							const rtm::vector4f range_min = rtm::vector_load(range_values);
							const rtm::vector4f range_extent = rtm::vector_load(range_values + 2);
							value0 = rtm::vector_mul_add(value0, range_extent, range_min);
							value1 = rtm::vector_mul_add(value1, range_extent, range_min);
							range_values += 4;
						}

						value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_alpha : alpha);

						const uint32_t num_sample_bits = num_bits_per_component * 2;
						track_bit_offset0 += num_sample_bits;
						track_bit_offset1 += num_sample_bits;
					}

					if (!writer.skip_track_float2(track_index))
						writer.write_float2(track_index, value);
				}
				else if (track_type == track_type8::float3f && decompression_settings_type::is_track_type_supported(track_type8::float3f))
				{
					rtm::vector4f value;
					if (num_bits_per_component == 0)	// Constant bit rate
					{
						value = rtm::vector_load(constant_values);
						constant_values += 3;
					}
					else
					{
						// By default, each sample of the track uses the same interpolator
						sample_interpolator_t interpolator = track_interpolator;
						if (has_sample_interpolators)
						{
							// Our first sample always dictates how we interpolate across to the next sample
							interpolator = unpack_sample_interpolator<is_v1>(animated_values, track_bit_offset0);
							track_bit_offset0 += k_num_sample_interpolator_bits;
							track_bit_offset1 += k_num_sample_interpolator_bits;
						}

						rtm::vector4f value0;
						rtm::vector4f value1;
						if (num_bits_per_component == 32)	// Raw bit rate
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector3_96_unsafe_le(animated_values, track_bit_offset0);
								value1 = unpack_vector3_96_unsafe_le(animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector3_96_unsafe_be(animated_values, track_bit_offset0);
								value1 = unpack_vector3_96_unsafe_be(animated_values, track_bit_offset1);
							}
						}
						else
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector3_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector3_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector3_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector3_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset1);
							}

							const rtm::vector4f range_min = rtm::vector_load(range_values);
							const rtm::vector4f range_extent = rtm::vector_load(range_values + 3);
							value0 = rtm::vector_mul_add(value0, range_extent, range_min);
							value1 = rtm::vector_mul_add(value1, range_extent, range_min);
							range_values += 6;
						}

						value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_alpha : alpha);

						const uint32_t num_sample_bits = num_bits_per_component * 3;
						track_bit_offset0 += num_sample_bits;
						track_bit_offset1 += num_sample_bits;
					}

					if (!writer.skip_track_float3(track_index))
						writer.write_float3(track_index, value);
				}
				else if (track_type == track_type8::float4f && decompression_settings_type::is_track_type_supported(track_type8::float4f))
				{
					rtm::vector4f value;
					if (num_bits_per_component == 0)	// Constant bit rate
					{
						value = rtm::vector_load(constant_values);
						constant_values += 4;
					}
					else
					{
						// By default, each sample of the track uses the same interpolator
						sample_interpolator_t interpolator = track_interpolator;
						if (has_sample_interpolators)
						{
							// Our first sample always dictates how we interpolate across to the next sample
							interpolator = unpack_sample_interpolator<is_v1>(animated_values, track_bit_offset0);
							track_bit_offset0 += k_num_sample_interpolator_bits;
							track_bit_offset1 += k_num_sample_interpolator_bits;
						}

						rtm::vector4f value0;
						rtm::vector4f value1;
						if (num_bits_per_component == 32)	// Raw bit rate
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector4_128_unsafe_le(animated_values, track_bit_offset0);
								value1 = unpack_vector4_128_unsafe_le(animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector4_128_unsafe_be(animated_values, track_bit_offset0);
								value1 = unpack_vector4_128_unsafe_be(animated_values, track_bit_offset1);
							}
						}
						else
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset1);
							}

							const rtm::vector4f range_min = rtm::vector_load(range_values);
							const rtm::vector4f range_extent = rtm::vector_load(range_values + 4);
							value0 = rtm::vector_mul_add(value0, range_extent, range_min);
							value1 = rtm::vector_mul_add(value1, range_extent, range_min);
							range_values += 8;
						}

						value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_alpha : alpha);

						const uint32_t num_sample_bits = num_bits_per_component * 4;
						track_bit_offset0 += num_sample_bits;
						track_bit_offset1 += num_sample_bits;
					}

					if (!writer.skip_track_float4(track_index))
						writer.write_float4(track_index, value);
				}
				else if (track_type == track_type8::vector4f && decompression_settings_type::is_track_type_supported(track_type8::vector4f))
				{
					rtm::vector4f value;
					if (num_bits_per_component == 0)	// Constant bit rate
					{
						value = rtm::vector_load(constant_values);
						constant_values += 4;
					}
					else
					{
						// By default, each sample of the track uses the same interpolator
						sample_interpolator_t interpolator = track_interpolator;
						if (has_sample_interpolators)
						{
							// Our first sample always dictates how we interpolate across to the next sample
							interpolator = unpack_sample_interpolator<is_v1>(animated_values, track_bit_offset0);
							track_bit_offset0 += k_num_sample_interpolator_bits;
							track_bit_offset1 += k_num_sample_interpolator_bits;
						}

						rtm::vector4f value0;
						rtm::vector4f value1;
						if (num_bits_per_component == 32)	// Raw bit rate
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector4_128_unsafe_le(animated_values, track_bit_offset0);
								value1 = unpack_vector4_128_unsafe_le(animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector4_128_unsafe_be(animated_values, track_bit_offset0);
								value1 = unpack_vector4_128_unsafe_be(animated_values, track_bit_offset1);
							}
						}
						else
						{
							if (static_condition<is_v1>::test())
							{
								value0 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, track_bit_offset1);
							}
							else
							{
								value0 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset0);
								value1 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, track_bit_offset1);
							}

							const rtm::vector4f range_min = rtm::vector_load(range_values);
							const rtm::vector4f range_extent = rtm::vector_load(range_values + 4);
							value0 = rtm::vector_mul_add(value0, range_extent, range_min);
							value1 = rtm::vector_mul_add(value1, range_extent, range_min);
							range_values += 8;
						}

						value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_alpha : alpha);

						const uint32_t num_sample_bits = num_bits_per_component * 4;
						track_bit_offset0 += num_sample_bits;
						track_bit_offset1 += num_sample_bits;
					}

					if (!writer.skip_track_vector4(track_index))
						writer.write_vector4(track_index, value);
				}
			}

			if (decompression_settings_type::disable_fp_exeptions())
				restore_fp_exceptions(fp_env);
		}

		template<class decompression_settings_type, class track_writer_type>
		inline void decompress_tracks_v0(const persistent_scalar_decompression_context_v0& context, track_writer_type& writer)
		{
			ACL_ASSERT(context.get_version() < compressed_tracks_version16::v02_03_99_0, "Unexpected version for decompress_tracks_v0");
			decompress_tracks_impl<decompression_settings_type, false>(context, writer);
		}

		template<class decompression_settings_type, class track_writer_type>
		inline void decompress_tracks_v1(const persistent_scalar_decompression_context_v0& context, track_writer_type& writer)
		{
			ACL_ASSERT(context.get_version() >= compressed_tracks_version16::v02_03_99_0, "Unexpected version for decompress_tracks_v1");
			decompress_tracks_impl<decompression_settings_type, true>(context, writer);
		}

		template<class decompression_settings_type, bool is_v1, class track_writer_type>
		inline void decompress_track_impl(const persistent_scalar_decompression_context_v0& context, uint32_t track_index, track_writer_type& writer)
		{
			const tracks_header_t& header = get_tracks_header(*context.tracks);
			const uint32_t num_tracks = header.get_num_tracks();
			if (num_tracks == 0)
				return;	// Empty track list

			ACL_ASSERT(context.sample_time >= 0.0, "Context not set to a valid sample time");
			if (context.sample_time < 0.0)
				return;	// Invalid sample time, we didn't seek yet

			ACL_ASSERT(track_index < num_tracks, "Invalid track index");
			if (track_index >= num_tracks)
				return;	// Invalid track index

			// Due to the SIMD operations, we sometimes overflow in the SIMD lanes not used.
			// Disable floating point exceptions to avoid issues.
			fp_environment fp_env;
			if (decompression_settings_type::disable_fp_exeptions())
				disable_fp_exceptions(fp_env);

			const scalar_tracks_header& scalars_header = get_scalar_tracks_header(*context.tracks);

			rtm::scalarf interpolation_alpha = rtm::scalar_set(context.interpolation_alpha);
			rtm::scalarf constant_interpolation_alpha = rtm::scalar_set(context.constant_interpolation_alpha);
			if (decompression_settings_type::is_per_track_rounding_supported())
			{
				const sample_rounding_policy rounding_policy = static_cast<sample_rounding_policy>(context.rounding_policy);
				const sample_rounding_policy rounding_policy_ = writer.get_rounding_policy(rounding_policy, track_index);
				ACL_ASSERT(rounding_policy_ != sample_rounding_policy::per_track, "track_writer::get_rounding_policy() cannot return per_track");

				const float alpha = apply_rounding_policy(context.interpolation_alpha, rounding_policy_);
				interpolation_alpha = rtm::scalar_set(alpha);
				if (decompression_settings_type::are_extended_samples_supported())
				{
					const bool use_constant_none = rounding_policy_ == sample_rounding_policy::none || rounding_policy_ == sample_rounding_policy::per_track;
					constant_interpolation_alpha = rtm::scalar_set(use_constant_none ? context.constant_interpolation_alpha : alpha);
				}
			}

			const compressed_tracks_version16 version = context.get_version();
			const uint8_t* num_bits_at_bit_rate = static_condition<is_v1>::test()
				? k_bit_rate_num_bits
				: (version == compressed_tracks_version16::v02_00_00 ? k_bit_rate_num_bits_v0 : k_bit_rate_num_bits);

#if defined(ACL_HAS_ASSERT_CHECKS)
			const uint32_t max_bit_rate = static_condition<is_v1>::test()
				? uint32_t(sizeof(k_bit_rate_num_bits))
				: (version == compressed_tracks_version16::v02_00_00 ? uint32_t(sizeof(k_bit_rate_num_bits_v0)) : uint32_t(sizeof(k_bit_rate_num_bits)));
#endif
			(void)version;

			const float* constant_values = scalars_header.get_track_constant_values();
			const float* range_values = scalars_header.get_track_range_values();

			const track_type8 track_type = header.get_track_type();
			const uint32_t num_element_components = get_track_num_sample_elements(track_type);
			uint32_t track_bit_offset = 0;

			const acl_impl::track_metadata* per_track_metadata = scalars_header.get_track_metadata();
			for (uint32_t scan_track_index = 0; scan_track_index < track_index; ++scan_track_index)
			{
				const acl_impl::track_metadata& metadata = per_track_metadata[scan_track_index];
				const uint32_t bit_rate = metadata.get_bit_rate();
				ACL_ASSERT(bit_rate < max_bit_rate, "Invalid bit rate: %u", bit_rate);
				const bool has_sample_interpolators = decompression_settings_type::are_extended_samples_supported() && metadata.get_sample_interpolation_mode() == acl_impl::sample_interpolation_mode_t::mixed;
				const uint32_t num_bits_per_component = num_bits_at_bit_rate[bit_rate];
				track_bit_offset += num_bits_per_component * num_element_components;
				track_bit_offset += has_sample_interpolators && num_bits_per_component != 0 ? k_num_sample_interpolator_bits : 0;

				if (num_bits_per_component == 0)	// Constant bit rate
					constant_values += num_element_components;
				else if (num_bits_per_component < 32)	// Not raw bit rate
					range_values += num_element_components * 2;
			}

			const acl_impl::track_metadata& metadata = per_track_metadata[track_index];
			const uint32_t bit_rate = metadata.get_bit_rate();
			ACL_ASSERT(bit_rate < max_bit_rate, "Invalid bit rate: %u", bit_rate);
			const acl_impl::sample_interpolation_mode_t interpolation_mode = decompression_settings_type::are_extended_samples_supported() ? metadata.get_sample_interpolation_mode() : acl_impl::sample_interpolation_mode_t::linear;
			const bool has_sample_interpolators = interpolation_mode == acl_impl::sample_interpolation_mode_t::mixed;
			const sample_interpolator_t track_interpolator = interpolation_mode == acl_impl::sample_interpolation_mode_t::constant ? sample_interpolator_t::constant : sample_interpolator_t::linear;
			const uint32_t num_bits_per_component = num_bits_at_bit_rate[bit_rate];

			const uint8_t* animated_values = scalars_header.get_track_animated_values();

			if (track_type == track_type8::float1f && decompression_settings_type::is_track_type_supported(track_type8::float1f))
			{
				rtm::scalarf value;
				if (num_bits_per_component == 0)	// Constant bit rate
					value = rtm::scalar_load_as_scalar(constant_values);
				else
				{
					// By default, each sample of the track uses the same interpolator
					sample_interpolator_t interpolator = track_interpolator;
					if (has_sample_interpolators)
					{
						// Our first sample always dictates how we interpolate across to the next sample
						interpolator = unpack_sample_interpolator<is_v1>(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
						track_bit_offset += k_num_sample_interpolator_bits;
					}

					rtm::scalarf value0;
					rtm::scalarf value1;
					if (num_bits_per_component == 32)	// Raw bit rate
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_scalarf_32_unsafe_le(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_scalarf_32_unsafe_le(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_scalarf_32_unsafe_be(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_scalarf_32_unsafe_be(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
					}
					else
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_scalarf_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_scalarf_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_scalarf_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_scalarf_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}

						const rtm::scalarf range_min = rtm::scalar_load_as_scalar(range_values);
						const rtm::scalarf range_extent = rtm::scalar_load_as_scalar(range_values + num_element_components);
						value0 = rtm::scalar_mul_add(value0, range_extent, range_min);
						value1 = rtm::scalar_mul_add(value1, range_extent, range_min);
					}

					value = rtm::scalar_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_interpolation_alpha : interpolation_alpha);
				}

				writer.write_float1(track_index, value);
			}
			else if (track_type == track_type8::float2f && decompression_settings_type::is_track_type_supported(track_type8::float2f))
			{
				rtm::vector4f value;
				if (num_bits_per_component == 0)	// Constant bit rate
					value = rtm::vector_load(constant_values);
				else
				{
					// By default, each sample of the track uses the same interpolator
					sample_interpolator_t interpolator = track_interpolator;
					if (has_sample_interpolators)
					{
						// Our first sample always dictates how we interpolate across to the next sample
						interpolator = unpack_sample_interpolator<is_v1>(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
						track_bit_offset += k_num_sample_interpolator_bits;
					}

					rtm::vector4f value0;
					rtm::vector4f value1;
					if (num_bits_per_component == 32)	// Raw bit rate
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector2_64_unsafe_le(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector2_64_unsafe_le(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector2_64_unsafe_be(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector2_64_unsafe_be(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
					}
					else
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector2_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector2_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector2_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector2_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}

						const rtm::vector4f range_min = rtm::vector_load(range_values);
						const rtm::vector4f range_extent = rtm::vector_load(range_values + num_element_components);
						value0 = rtm::vector_mul_add(value0, range_extent, range_min);
						value1 = rtm::vector_mul_add(value1, range_extent, range_min);
					}

					value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_interpolation_alpha : interpolation_alpha);
				}

				writer.write_float2(track_index, value);
			}
			else if (track_type == track_type8::float3f && decompression_settings_type::is_track_type_supported(track_type8::float3f))
			{
				rtm::vector4f value;
				if (num_bits_per_component == 0)	// Constant bit rate
					value = rtm::vector_load(constant_values);
				else
				{
					// By default, each sample of the track uses the same interpolator
					sample_interpolator_t interpolator = track_interpolator;
					if (has_sample_interpolators)
					{
						// Our first sample always dictates how we interpolate across to the next sample
						interpolator = unpack_sample_interpolator<is_v1>(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
						track_bit_offset += k_num_sample_interpolator_bits;
					}

					rtm::vector4f value0;
					rtm::vector4f value1;
					if (num_bits_per_component == 32)	// Raw bit rate
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector3_96_unsafe_le(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector3_96_unsafe_le(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector3_96_unsafe_be(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector3_96_unsafe_be(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
					}
					else
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector3_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector3_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector3_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector3_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}

						const rtm::vector4f range_min = rtm::vector_load(range_values);
						const rtm::vector4f range_extent = rtm::vector_load(range_values + num_element_components);
						value0 = rtm::vector_mul_add(value0, range_extent, range_min);
						value1 = rtm::vector_mul_add(value1, range_extent, range_min);
					}

					value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_interpolation_alpha : interpolation_alpha);
				}

				writer.write_float3(track_index, value);
			}
			else if (track_type == track_type8::float4f && decompression_settings_type::is_track_type_supported(track_type8::float4f))
			{
				rtm::vector4f value;
				if (num_bits_per_component == 0)	// Constant bit rate
					value = rtm::vector_load(constant_values);
				else
				{
					// By default, each sample of the track uses the same interpolator
					sample_interpolator_t interpolator = track_interpolator;
					if (has_sample_interpolators)
					{
						// Our first sample always dictates how we interpolate across to the next sample
						interpolator = unpack_sample_interpolator<is_v1>(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
						track_bit_offset += k_num_sample_interpolator_bits;
					}

					rtm::vector4f value0;
					rtm::vector4f value1;
					if (num_bits_per_component == 32)	// Raw bit rate
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector4_128_unsafe_le(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_128_unsafe_le(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector4_128_unsafe_be(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_128_unsafe_be(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
					}
					else
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}

						const rtm::vector4f range_min = rtm::vector_load(range_values);
						const rtm::vector4f range_extent = rtm::vector_load(range_values + num_element_components);
						value0 = rtm::vector_mul_add(value0, range_extent, range_min);
						value1 = rtm::vector_mul_add(value1, range_extent, range_min);
					}

					value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_interpolation_alpha : interpolation_alpha);
				}

				writer.write_float4(track_index, value);
			}
			else if (track_type == track_type8::vector4f && decompression_settings_type::is_track_type_supported(track_type8::vector4f))
			{
				rtm::vector4f value;
				if (num_bits_per_component == 0)	// Constant bit rate
					value = rtm::vector_load(constant_values);
				else
				{
					// By default, each sample of the track uses the same interpolator
					sample_interpolator_t interpolator = track_interpolator;
					if (has_sample_interpolators)
					{
						// Our first sample always dictates how we interpolate across to the next sample
						interpolator = unpack_sample_interpolator<is_v1>(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
						track_bit_offset += k_num_sample_interpolator_bits;
					}

					rtm::vector4f value0;
					rtm::vector4f value1;
					if (num_bits_per_component == 32)	// Raw bit rate
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector4_128_unsafe_le(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_128_unsafe_le(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector4_128_unsafe_be(animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_128_unsafe_be(animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
					}
					else
					{
						if (static_condition<is_v1>::test())
						{
							value0 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_uXX_unsafe_le(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}
						else
						{
							value0 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[0] + track_bit_offset);
							value1 = unpack_vector4_uXX_unsafe_be(num_bits_per_component, animated_values, context.key_frame_bit_offsets[1] + track_bit_offset);
						}

						const rtm::vector4f range_min = rtm::vector_load(range_values);
						const rtm::vector4f range_extent = rtm::vector_load(range_values + num_element_components);
						value0 = rtm::vector_mul_add(value0, range_extent, range_min);
						value1 = rtm::vector_mul_add(value1, range_extent, range_min);
					}

					value = rtm::vector_lerp(value0, value1, interpolator == sample_interpolator_t::constant ? constant_interpolation_alpha : interpolation_alpha);
				}

				writer.write_vector4(track_index, value);
			}

			if (decompression_settings_type::disable_fp_exeptions())
				restore_fp_exceptions(fp_env);
		}

		template<class decompression_settings_type, class track_writer_type>
		inline void decompress_track_v0(const persistent_scalar_decompression_context_v0& context, uint32_t track_index, track_writer_type& writer)
		{
			ACL_ASSERT(context.get_version() < compressed_tracks_version16::v02_03_99_0, "Unexpected version for decompress_track_v0");
			decompress_track_impl<decompression_settings_type, false>(context, track_index, writer);
		}

		template<class decompression_settings_type, class track_writer_type>
		inline void decompress_track_v1(const persistent_scalar_decompression_context_v0& context, uint32_t track_index, track_writer_type& writer)
		{
			ACL_ASSERT(context.get_version() >= compressed_tracks_version16::v02_03_99_0, "Unexpected version for decompress_track_v1");
			decompress_track_impl<decompression_settings_type, true>(context, track_index, writer);
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

#if defined(RTM_COMPILER_MSVC)
	#pragma warning(pop)
#endif

ACL_IMPL_FILE_PRAGMA_POP
