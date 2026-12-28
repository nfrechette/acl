#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2019 Nicholas Frechette & Animation Compression Library contributors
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
#include "acl/core/algorithm_types.h"
#include "acl/core/compressed_tracks_version.h"
#include "acl/core/memory_utils.h"
#include "acl/core/ptr_offset.h"
#include "acl/core/quality_tiers.h"
#include "acl/core/range_reduction_types.h"
#include "acl/core/track_formats.h"
#include "acl/core/track_types.h"
#include "acl/core/impl/atomic.impl.h"
#include "acl/core/impl/bit_cast.impl.h"
#include "acl/core/impl/compiler_utils.h"

#include <rtm/scalard.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

ACL_IMPL_FILE_PRAGMA_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	class compressed_tracks;

	namespace acl_impl
	{
		// Common header to all binary formats
		struct raw_buffer_header
		{
			// Total size in bytes of the raw buffer.
			uint32_t		size;

			// Hash of the raw buffer.
			uint32_t		hash;
		};

		inline uint32_t float_to_u32_bits(float value)
		{
			uint32_t bits;
			std::memcpy(&bits, &value, sizeof(bits));
			return bits;
		}

		inline float u32_bits_to_float(uint32_t bits)
		{
			float value;
			std::memcpy(&value, &bits, sizeof(value));
			return value;
		}

		// Converts a double sample rate to a 48-bit rational (uint32_t / uint16_t).
		// Uses den == 0 as a sentinel that stores an IEEE 754 float in num.
		// This fallback runs for zero, negative, non-finite, or out-of-range rates,
		// and when the float value is closer than the best rational approximation.
		inline void encode_sample_rate_rational(double sample_rate, uint32_t& out_num, uint16_t& out_den)
		{
			if (sample_rate <= 0.0 || !rtm::scalar_is_finite(sample_rate))
			{
				out_num = float_to_u32_bits(float(sample_rate));
				out_den = 0;
				return;
			}

			constexpr uint64_t k_max_num = 0xFFFFFFFFULL;
			constexpr uint64_t k_max_den = 0xFFFFULL;

			if (sample_rate > double(k_max_num) || sample_rate < (1.0 / double(k_max_den)))
			{
				out_num = float_to_u32_bits(float(sample_rate));
				out_den = 0;
				return;
			}

			const double floored = rtm::scalar_floor(sample_rate);
			if (floored == sample_rate)
			{
				out_num = static_cast<uint32_t>(floored);
				out_den = 1;
				return;
			}

			// Continued fraction convergents bounded by k_max_num and k_max_den.
			uint64_t p0 = 0;
			uint64_t q0 = 1;
			uint64_t p1 = 1;
			uint64_t q1 = 0;
			double remainder = sample_rate;

			uint64_t best_p = 0;
			uint64_t best_q = 0;
			double best_err = std::numeric_limits<double>::infinity();

			for (uint32_t iter = 0; iter < 64; ++iter)
			{
				const double a_f = rtm::scalar_floor(remainder);
				if (a_f > double(k_max_num))
					break;

				const uint64_t a = static_cast<uint64_t>(a_f);

				uint64_t k = a;
				bool capped = false;
				if (p1 != 0 && (p0 > k_max_num || k > (k_max_num - p0) / p1))
				{
					k = p0 <= k_max_num ? (k_max_num - p0) / p1 : 0;
					capped = true;
				}
				if (q1 != 0 && (q0 > k_max_den || k > (k_max_den - q0) / q1))
				{
					k = q0 <= k_max_den ? (k_max_den - q0) / q1 : 0;
					capped = true;
				}

				if (k == 0)
				{
					if (iter != 0 || capped)
						break;

					// sample_rate < 1.0: record the leading zero term and advance.
					p0 = p1;
					q0 = q1;
					p1 = 0;
					q1 = 1;
				}
				else
				{
					const uint64_t p2 = k * p1 + p0;
					const uint64_t q2 = k * q1 + q0;
					const double approx = double(p2) / double(q2);
					const double err = std::abs(approx - sample_rate);
					if (err < best_err)
					{
						best_err = err;
						best_p = p2;
						best_q = q2;
						if (err == 0.0)
							break;
					}

					if (capped)
						break;

					p0 = p1;
					q0 = q1;
					p1 = p2;
					q1 = q2;
				}

				const double frac = remainder - a_f;
				if (frac == 0.0)
					break;

				remainder = 1.0 / frac;
			}

			const double float_err = std::abs(double(float(sample_rate)) - sample_rate);
			if (best_q != 0 && best_err <= float_err)
			{
				out_num = static_cast<uint32_t>(best_p);
				out_den = static_cast<uint16_t>(best_q);
			}
			else
			{
				out_num = float_to_u32_bits(float(sample_rate));
				out_den = 0;
			}
		}

		// Miscellaneous packed values shared by tracks_header_v1_t and tracks_header_v2_t.
		//
		// Scalar tracks use it like this (listed from LSB):
		// Bits [0, 21): unused (21 bits; bits [0, 29) unused in v2.0 - v2.2)
		// Bits [21, 29): track_type8 (8 bits, v2.3+ only)
		// Bit 29: has extended samples? True when a track does not use the linear sample interpolation mode. See sample_interpolation_mode_t for details.
		// Bit 30: is wrap optimized? See sample_looping_policy for details.
		// Bit 31: has metadata?
		//
		// Transform tracks use it like this (listed from LSB):
		// Bit 0: has scale?
		// Bit 1: default scale: 0,0,0 or 1,1,1 (bool/bit)
		// Bit 2: scale format
		// Bit 3: translation format
		// Bits [4, 8): rotation format (4 bits)
		// Bit 8: has database?
		// Bit 9: has trivial default values? Non-trivial default values indicate that extra data beyond the clip will be needed at decompression (e.g. bind pose)
		// Bit 10: has stripped keyframes?
		// Bits [11, 21): unused (10 bits; bits [11, 30) unused in v2.0 - v2.2)
		// Bits [21, 29): track_type8 (8 bits, v2.3+ only)
		// Bit 29: unused on transform tracks
		// Bit 30: is wrap optimized? See sample_looping_policy for details.
		// Bit 31: has metadata?
		struct tracks_header_misc_t
		{
			uint32_t value;

			// Transform only
			bool get_has_scale() const { return (value & 1U) != 0U; }
			void set_has_scale(bool has_scale) { value = (value & ~1U) | static_cast<uint32_t>(has_scale); }
			int32_t get_default_scale() const { return static_cast<int32_t>((value >> 1U) & 1U); }
			void set_default_scale(uint32_t scale) { ACL_ASSERT(scale == 0U || scale == 1U, "Invalid default scale"); value = (value & ~(1U << 1U)) | (scale << 1U); }
			vector_format8 get_scale_format() const { return static_cast<vector_format8>((value >> 2U) & 1U); }
			void set_scale_format(vector_format8 format) { value = (value & ~(1U << 2U)) | (static_cast<uint32_t>(format) << 2U); }
			vector_format8 get_translation_format() const { return static_cast<vector_format8>((value >> 3U) & 1U); }
			void set_translation_format(vector_format8 format) { value = (value & ~(1U << 3U)) | (static_cast<uint32_t>(format) << 3U); }
			rotation_format8 get_rotation_format() const { return static_cast<rotation_format8>((value >> 4U) & 15U); }
			void set_rotation_format(rotation_format8 format) { value = (value & ~(15U << 4U)) | (static_cast<uint32_t>(format) << 4U); }
			bool get_has_database() const { return (value & (1U << 8U)) != 0U; }
			void set_has_database(bool has_database) { value = (value & ~(1U << 8U)) | (static_cast<uint32_t>(has_database) << 8U); }
			bool get_has_trivial_default_values() const { return (value & (1U << 9U)) != 0U; }
			void set_has_trivial_default_values(bool has_trivial_default_values) { value = (value & ~(1U << 9U)) | (static_cast<uint32_t>(has_trivial_default_values) << 9U); }
			bool get_has_stripped_keyframes() const { return (value & (1U << 10U)) != 0U; }
			void set_has_stripped_keyframes(bool has_stripped_keyframes) { value = (value & ~(1U << 10U)) | (static_cast<uint32_t>(has_stripped_keyframes) << 10U); }

			// v2.3+ only
			track_type8 get_track_type_v2() const { return static_cast<track_type8>((value >> 21U) & 0xFFU); }
			void set_track_type_v2(track_type8 track_type) { value = (value & ~(0xFFU << 21U)) | (static_cast<uint32_t>(track_type) << 21U); }

			// Scalar only
			bool get_has_extended_samples() const { return (value & (1U << 29U)) != 0U; }
			void set_has_extended_samples(bool has_extended_samples) { value = (value & ~(1U << 29U)) | (static_cast<uint32_t>(has_extended_samples) << 29U); }

			// Common
			bool get_is_wrap_optimized() const { return (value & (1U << 30U)) != 0U; }
			void set_is_wrap_optimized(bool is_wrap_optimized) { value = (value & ~(1U << 30U)) | (static_cast<uint32_t>(is_wrap_optimized) << 30U); }
			bool get_has_metadata() const { return (value >> 31U) != 0U; }
			void set_has_metadata(bool has_metadata) { value = (value & ~(1U << 31U)) | (static_cast<uint32_t>(has_metadata) << 31U); }
		};

		// Header for 'compressed_tracks' (v2.0 - v2.2)
		// Keep this struct at 24 bytes (32 bytes with raw_buffer_header) on all platforms.
		struct tracks_header_v1_t
		{
			// Serialization tag used to distinguish raw buffer types.
			uint32_t						tag;

			// Serialization version used to compress the tracks.
			compressed_tracks_version16		version;

			// Compression algorithm used to compress the tracks.
			algorithm_type8					algorithm_type;

			// Type of tracks stored.
			track_type8						track_type;

			// Number of tracks stored.
			uint32_t						num_tracks;

			// Number of samples per track.
			uint32_t						num_samples;

			// Sample rate of the track list in Hz.
			float							sample_rate;

			// Miscellaneous packed values.
			tracks_header_misc_t			misc_packed;

			track_type8 get_track_type() const { return track_type; }
			double get_sample_rate() const { return double(sample_rate); }

			vector_format8 get_scale_format() const { ACL_ASSERT(is_transform_track_type(track_type), "Transform tracks only"); return misc_packed.get_scale_format(); }
		};

		// Header for 'compressed_tracks' (v2.3+)
		// Keep this struct at 24 bytes (32 bytes with raw_buffer_header) on all platforms.
		struct tracks_header_v2_t
		{
			// Serialization tag used to distinguish raw buffer types.
			uint32_t						tag;

			// Serialization version used to compress the tracks.
			compressed_tracks_version16		version;

			// Denominator of the rational sample rate. When 0, sample_rate_num holds an IEEE 754 float.
			uint16_t						sample_rate_den;

			// Numerator of the rational sample rate (or IEEE 754 float bits when sample_rate_den == 0).
			uint32_t						sample_rate_num;

			// Number of tracks stored.
			uint32_t						num_tracks;

			// Number of samples per track.
			uint32_t						num_samples;

			// Miscellaneous packed values.
			tracks_header_misc_t			misc_packed;

			track_type8 get_track_type() const { return misc_packed.get_track_type_v2(); }
			void set_track_type(track_type8 track_type) { misc_packed.set_track_type_v2(track_type); }

			double get_sample_rate() const
			{
				return sample_rate_den != 0U
					? double(sample_rate_num) / double(sample_rate_den)
					: double(u32_bits_to_float(sample_rate_num));
			}

			void set_sample_rate(double sample_rate)
			{
				encode_sample_rate_rational(sample_rate, sample_rate_num, sample_rate_den);
			}

			// Transform only
			bool get_has_scale() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_scale(); }
			void set_has_scale(bool has_scale) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_scale(has_scale); }
			int32_t get_default_scale() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_default_scale(); }
			void set_default_scale(uint32_t scale) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_default_scale(scale); }
			vector_format8 get_scale_format() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_scale_format(); }
			void set_scale_format(vector_format8 format) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_scale_format(format); }
			vector_format8 get_translation_format() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_translation_format(); }
			void set_translation_format(vector_format8 format) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_translation_format(format); }
			rotation_format8 get_rotation_format() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_rotation_format(); }
			void set_rotation_format(rotation_format8 format) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_rotation_format(format); }
			bool get_has_database() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_database(); }
			void set_has_database(bool has_database) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_database(has_database); }
			bool get_has_trivial_default_values() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_trivial_default_values(); }
			void set_has_trivial_default_values(bool has_trivial_default_values) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_trivial_default_values(has_trivial_default_values); }
			bool get_has_stripped_keyframes() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_stripped_keyframes(); }
			void set_has_stripped_keyframes(bool has_stripped_keyframes) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_stripped_keyframes(has_stripped_keyframes); }

			// Scalar only
			bool get_has_extended_samples() const { return misc_packed.get_has_extended_samples(); }
			void set_has_extended_samples(bool has_extended_samples) { misc_packed.set_has_extended_samples(has_extended_samples); }

			// Common
			bool get_is_wrap_optimized() const { return misc_packed.get_is_wrap_optimized(); }
			void set_is_wrap_optimized(bool is_wrap_optimized) { misc_packed.set_is_wrap_optimized(is_wrap_optimized); }
			bool get_has_metadata() const { return misc_packed.get_has_metadata(); }
			void set_has_metadata(bool has_metadata) { misc_packed.set_has_metadata(has_metadata); }
		};

		// Version-neutral header view for 'compressed_tracks' (v2.0+).
		// Dispatches version-dependent fields to tracks_header_v1_t or tracks_header_v2_t via bit_cast.
		// Keep this struct at 24 bytes (32 bytes with raw_buffer_header) on all platforms.
		struct tracks_header_t
		{
			// Serialization tag used to distinguish raw buffer types.
			uint32_t						tag;

			// Serialization version used to compress the tracks.
			compressed_tracks_version16		version;

			// Version-specific payload (bytes [6, 20)).
			uint8_t							payload[14];

			// Miscellaneous packed values (bytes [20, 24)).
			tracks_header_misc_t			misc_packed;

			bool is_legacy_header() const { return version <= compressed_tracks_version16::v02_02_00; }

			const tracks_header_v1_t& as_v1() const
			{
				ACL_ASSERT(is_legacy_header(), "Use as_v1 only with v2.0 - v2.2 headers");
				return *bit_cast<const tracks_header_v1_t*>(this);
			}

			const tracks_header_v2_t& as_v2() const
			{
				ACL_ASSERT(!is_legacy_header(), "Use as_v2 only with v2.3+ headers");
				return *bit_cast<const tracks_header_v2_t*>(this);
			}

			algorithm_type8 get_algorithm_type() const
			{
				if (is_legacy_header())
					return as_v1().algorithm_type;

				return algorithm_type8::uniformly_sampled;
			}

			track_type8 get_track_type() const
			{
				if (is_legacy_header())
					return as_v1().track_type;

				return misc_packed.get_track_type_v2();
			}

			uint32_t get_num_tracks() const { return is_legacy_header() ? as_v1().num_tracks : as_v2().num_tracks; }
			uint32_t get_num_samples() const { return is_legacy_header() ? as_v1().num_samples : as_v2().num_samples; }
			double get_sample_rate() const { return is_legacy_header() ? as_v1().get_sample_rate() : as_v2().get_sample_rate(); }

			// Transform only
			bool get_has_scale() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_scale(); }
			void set_has_scale(bool has_scale) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_scale(has_scale); }
			int32_t get_default_scale() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_default_scale(); }
			void set_default_scale(uint32_t scale) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_default_scale(scale); }
			vector_format8 get_scale_format() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_scale_format(); }
			void set_scale_format(vector_format8 format) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_scale_format(format); }
			vector_format8 get_translation_format() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_translation_format(); }
			void set_translation_format(vector_format8 format) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_translation_format(format); }
			rotation_format8 get_rotation_format() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_rotation_format(); }
			void set_rotation_format(rotation_format8 format) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_rotation_format(format); }
			bool get_has_database() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_database(); }
			void set_has_database(bool has_database) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_database(has_database); }
			bool get_has_trivial_default_values() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_trivial_default_values(); }
			void set_has_trivial_default_values(bool has_trivial_default_values) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_trivial_default_values(has_trivial_default_values); }
			bool get_has_stripped_keyframes() const { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); return misc_packed.get_has_stripped_keyframes(); }
			void set_has_stripped_keyframes(bool has_stripped_keyframes) { ACL_ASSERT(is_transform_track_type(get_track_type()), "Transform tracks only"); misc_packed.set_has_stripped_keyframes(has_stripped_keyframes); }

			// Scalar only
			bool get_has_extended_samples() const { return misc_packed.get_has_extended_samples(); }
			void set_has_extended_samples(bool has_extended_samples) { misc_packed.set_has_extended_samples(has_extended_samples); }

			// Common
			bool get_is_wrap_optimized() const { return misc_packed.get_is_wrap_optimized(); }
			void set_is_wrap_optimized(bool is_wrap_optimized) { misc_packed.set_is_wrap_optimized(is_wrap_optimized); }
			bool get_has_metadata() const { return misc_packed.get_has_metadata(); }
			void set_has_metadata(bool has_metadata) { misc_packed.set_has_metadata(has_metadata); }
		};

		static_assert(sizeof(tracks_header_misc_t) == 4, "Unexpected tracks_header_misc_t size");
		static_assert(sizeof(tracks_header_v1_t) == 24, "Unexpected tracks_header_v1_t size");
		static_assert(sizeof(tracks_header_v2_t) == 24, "Unexpected tracks_header_v2_t size");
		static_assert(sizeof(tracks_header_t) == 24, "Unexpected tracks_header_t size");
		static_assert(offsetof(tracks_header_v1_t, version) == 4, "Unexpected v1 version offset");
		static_assert(offsetof(tracks_header_v2_t, version) == 4, "Unexpected v2 version offset");
		static_assert(offsetof(tracks_header_t, version) == 4, "Unexpected version offset");
		static_assert(offsetof(tracks_header_v1_t, algorithm_type) == 6, "Unexpected v1 algorithm_type offset");
		static_assert(offsetof(tracks_header_v1_t, track_type) == 7, "Unexpected v1 track_type offset");
		static_assert(offsetof(tracks_header_v1_t, num_tracks) == 8, "Unexpected v1 num_tracks offset");
		static_assert(offsetof(tracks_header_v1_t, num_samples) == 12, "Unexpected v1 num_samples offset");
		static_assert(offsetof(tracks_header_v1_t, sample_rate) == 16, "Unexpected v1 sample_rate offset");
		static_assert(offsetof(tracks_header_v1_t, misc_packed) == 20, "Unexpected v1 misc_packed offset");
		static_assert(offsetof(tracks_header_v2_t, sample_rate_den) == 6, "Unexpected v2 sample_rate_den offset");
		static_assert(offsetof(tracks_header_v2_t, sample_rate_num) == 8, "Unexpected v2 sample_rate_num offset");
		static_assert(offsetof(tracks_header_v2_t, num_tracks) == 12, "Unexpected v2 num_tracks offset");
		static_assert(offsetof(tracks_header_v2_t, num_samples) == 16, "Unexpected v2 num_samples offset");
		static_assert(offsetof(tracks_header_v2_t, misc_packed) == 20, "Unexpected v2 misc_packed offset");
		static_assert(offsetof(tracks_header_t, misc_packed) == 20, "Unexpected misc_packed offset");

		//////////////////////////////////////////////////////////////////////////
		// Returns true if the scale sub-tracks store a single component (a uniform scale).
		// VQS clips (vqsf) have a uniform scale. Decompression writes it with 'write_scale(uint32_t, rtm::scalarf_arg0)'.
		template<class tracks_header_type>
		inline bool has_uniform_scale(const tracks_header_type& header) { return header.get_track_type() == track_type8::vqsf; }

		// How the samples of a scalar track interpolate.
		// These values are serialized, do not change them once assigned.
		enum class sample_interpolation_mode_t : uint8_t
		{
			// Each sample uses linear interpolation.
			// The animated data does not store the sample interpolators.
			linear		= 0,

			// The samples use different interpolators.
			// The animated data stores the interpolator of each sample (see sample_interpolator_t).
			mixed		= 1,

			// Each sample uses constant interpolation.
			// The animated data does not store the sample interpolators.
			constant	= 2,
		};

		// The number of bits that the animated data uses for the interpolator of a sample.
		// This value is serialized, do not change it.
		constexpr uint32_t k_num_sample_interpolator_bits = 1;

		// Scalar track metadata
		struct track_metadata
		{
			// Packing (listed from LSB):
			// Bits [0, 5): bit rate
			// Bits [5, 7): sample interpolation mode, see sample_interpolation_mode_t
			// Bit 7: unused
			uint8_t packed;

			uint8_t get_bit_rate() const { return packed & 31; }
			void set_bit_rate(uint8_t bit_rate) { ACL_ASSERT(bit_rate < 32, "Unexpected bit rate value"); packed = (packed & ~31) | bit_rate; }
			sample_interpolation_mode_t get_sample_interpolation_mode() const { return static_cast<sample_interpolation_mode_t>((packed >> 5) & 3); }
			void set_sample_interpolation_mode(sample_interpolation_mode_t mode) { ACL_ASSERT(static_cast<uint8_t>(mode) < 3, "Unexpected sample interpolation mode"); packed = static_cast<uint8_t>((packed & ~(3 << 5)) | (static_cast<uint8_t>(mode) << 5)); }
		};

		// Header for scalar 'compressed_tracks'
		struct scalar_tracks_header
		{
			// The number of bits used for a whole frame of data.
			// The sum of one sample per track with all bit rates taken into account.
			uint32_t						num_bits_per_frame;

			// Various data offsets relative to the start of this header.
			ptr_offset32<track_metadata>	metadata_per_track;
			ptr_offset32<float>				track_constant_values;
			ptr_offset32<float>				track_range_values;
			ptr_offset32<uint8_t>			track_animated_values;

			//////////////////////////////////////////////////////////////////////////

			track_metadata*					get_track_metadata() { return metadata_per_track.add_to(this); }
			const track_metadata*			get_track_metadata() const { return metadata_per_track.add_to(this); }

			float*							get_track_constant_values() { return track_constant_values.add_to(this); }
			const float*					get_track_constant_values() const { return track_constant_values.add_to(this); }

			float*							get_track_range_values() { return track_range_values.add_to(this); }
			const float*					get_track_range_values() const { return track_range_values.add_to(this); }

			uint8_t*						get_track_animated_values() { return track_animated_values.add_to(this); }
			const uint8_t*					get_track_animated_values() const { return track_animated_values.add_to(this); }
		};

		////////////////////////////////////////////////////////////////////////////////
		// A compressed clip segment header. Each segment is built from a uniform number
		// of samples per track. A clip is split into one or more segments.
		////////////////////////////////////////////////////////////////////////////////
		struct segment_header
		{
			// Number of bits used by a fully animated pose (excludes default/constant tracks).
			uint32_t						animated_pose_bit_size;

			// Number of bits used by a fully animated pose per sub-track type (excludes default/constant tracks).
			uint32_t						animated_rotation_bit_size;
			uint32_t						animated_translation_bit_size;

			// Offset to the animated segment data, relative to the start of the transform_tracks_header
			// Segment data is partitioned as follows:
			//    - format per variable track (no alignment)
			//    - range data per variable track (only when more than one segment) (2 byte alignment)
			//    - track data sorted per sample then per track (4 byte alignment)
			ptr_offset32<uint8_t>			segment_data;
		};

		////////////////////////////////////////////////////////////////////////////////
		// A compressed clip segment header. Each segment is built from a uniform number
		// of samples per track. A clip is split into one or more segments.
		// Only valid when a clip is split into a database or when keyframe stripping is enabled.
		////////////////////////////////////////////////////////////////////////////////
		struct stripped_segment_header_t : segment_header
		{
			// Bit set of which sample indices are stored in this clip (database tier 0).
			uint32_t						sample_indices;
		};

		struct database_runtime_clip_header;	// Forward declare

		// Header for database related metadata in 'compressed_tracks'
		struct tracks_database_header
		{
			// Offset of the runtime clip header to update when we stream in/out.
			ptr_offset32<database_runtime_clip_header>		clip_header_offset;

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			database_runtime_clip_header*					get_clip_header(void* base) { return clip_header_offset.add_to(base); }
			const database_runtime_clip_header*				get_clip_header(const void* base) const { return clip_header_offset.add_to(base); }
		};

		//////////////////////////////////////////////////////////////////////////
		// A 32 bit integer that contains packed sub-track types.
		// Each sub-track type uses 2 bits: 0 = default or unused slot, 1 = constant, 2 = animated.
		// Versions before v02_03_99_0 pack sub-track 0 at the MSB (bits [31:30]).
		// Starting with v02_03_99_0, sub-track 0 starts at the LSB (bits [1:0]).
		//////////////////////////////////////////////////////////////////////////
		struct packed_sub_track_types
		{
			uint32_t types;
		};

		const uint32_t k_num_sub_tracks_per_packed_entry = 16;	// 2 bits each within a 32 bit entry

		// Reverses the order of the 16 two-bit sub-track entries (MSB-first <-> LSB-first).
		RTM_FORCE_INLINE uint32_t reverse_packed_sub_track_types(uint32_t packed_entry)
		{
			// Swap bytes: [0..3][4..7][8..11][12..15] -> [12..15][8..11][4..7][0..3]
			packed_entry = byte_swap(packed_entry);
			// Swap 4-bit nibbles within each byte
			packed_entry = ((packed_entry & 0xF0F0F0F0U) >> 4U) | ((packed_entry & 0x0F0F0F0FU) << 4U);
			// Swap 2-bit pairs within each nibble
			packed_entry = ((packed_entry & 0xCCCCCCCCU) >> 2U) | ((packed_entry & 0x33333333U) << 2U);
			return packed_entry;
		}

		// Header for transform 'compressed_tracks'
		struct transform_tracks_header
		{
			transform_tracks_header() = delete;	// Not needed

			// The number of segments contained.
			uint32_t						num_segments;

			// The number of animated rot/trans/scale tracks.
			uint32_t						num_animated_variable_sub_tracks;		// Might be padded with dummy tracks for alignment
			uint32_t						num_animated_rotation_sub_tracks;
			uint32_t						num_animated_translation_sub_tracks;
			uint32_t						num_animated_scale_sub_tracks;

			// The number of constant sub-track samples stored, does not include default samples
			uint32_t						num_constant_rotation_samples;
			uint32_t						num_constant_translation_samples;
			uint32_t						num_constant_scale_samples;

			// Offset to the database metadata header.
			ptr_offset32<tracks_database_header>	database_header_offset;

			// Offset to the segment headers data.
			union
			{
				ptr_offset32<segment_header>			segment_headers_offset;
				ptr_offset32<stripped_segment_header_t>	stripped_segment_headers_offset;
			};

			// Offset to the packed sub-track types.
			ptr_offset32<packed_sub_track_types>	sub_track_types_offset;

			// Offset to the constant tracks data.
			ptr_offset32<uint8_t>			constant_track_data_offset;

			// Offset to the clip range data.
			ptr_offset32<uint8_t>			clip_range_data_offset;					// TODO: Make this offset optional? Only present if using variable bit rate

			//////////////////////////////////////////////////////////////////////////

			bool							has_multiple_segments() const { return num_segments > 1; }

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			uint32_t*						get_segment_start_indices() { ACL_ASSERT(has_multiple_segments(), "Must have multiple segments to contain segment indices"); return add_offset_to_ptr<uint32_t>(this, align_to(sizeof(transform_tracks_header), 4)); }
			const uint32_t*					get_segment_start_indices() const { ACL_ASSERT(has_multiple_segments(), "Must have multiple segments to contain segment indices"); return add_offset_to_ptr<const uint32_t>(this, align_to(sizeof(transform_tracks_header), 4)); }

			tracks_database_header*			get_database_header() { return database_header_offset.safe_add_to(this); }
			const tracks_database_header*	get_database_header() const { return database_header_offset.safe_add_to(this); }

			segment_header*					get_segment_headers() { return segment_headers_offset.add_to(this); }
			const segment_header*			get_segment_headers() const { return segment_headers_offset.add_to(this); }

			stripped_segment_header_t*			get_stripped_segment_headers() { return stripped_segment_headers_offset.add_to(this); }
			const stripped_segment_header_t*	get_stripped_segment_headers() const { return stripped_segment_headers_offset.add_to(this); }

			packed_sub_track_types*			get_sub_track_types() { return sub_track_types_offset.add_to(this); }
			const packed_sub_track_types*	get_sub_track_types() const { return sub_track_types_offset.add_to(this); }

			uint8_t*						get_constant_track_data() { return constant_track_data_offset.add_to(this); }
			const uint8_t*					get_constant_track_data() const { return constant_track_data_offset.add_to(this); }

			uint8_t*						get_clip_range_data() { return clip_range_data_offset.add_to(this); }
			const uint8_t*					get_clip_range_data() const { return clip_range_data_offset.add_to(this); }

			//////////////////////////////////////////////////////////////////////////
			// Returns the size in bytes of the range data of a segment.
			// Each variable sub-track has 6 bytes (2 bytes per component).
			// A uniform scale (vqsf) has 2 bytes (X component only).
			template<class tracks_header_type>
			uint32_t						get_segment_range_data_size(const tracks_header_type& header_) const
			{
				if (!has_multiple_segments())
					return 0;

				uint32_t num_range_components = 6 * num_animated_variable_sub_tracks;
				if (has_uniform_scale(header_) && is_vector_format_variable(header_.get_scale_format()))
					num_range_components -= 4 * num_animated_scale_sub_tracks;

				return k_segment_range_reduction_num_bytes_per_component * num_range_components;
			}

			template<class tracks_header_type, class segment_header_type>
			void							get_segment_data(const tracks_header_type& header_, const segment_header_type& header, uint8_t*& out_format_per_track_data, uint8_t*& out_range_data, uint8_t*& out_animated_data)
			{
				uint8_t* segment_data = header.segment_data.add_to(this);

				uint8_t* format_per_track_data = segment_data;

				uint8_t* range_data = align_to(format_per_track_data + num_animated_variable_sub_tracks, 2);
				const uint32_t range_data_size = get_segment_range_data_size(header_);

				uint8_t* animated_data = align_to(range_data + range_data_size, 4);

				out_format_per_track_data = format_per_track_data;
				out_range_data = range_data;
				out_animated_data = animated_data;
			}

			template<class tracks_header_type, class segment_header_type>
			void							get_segment_data(const tracks_header_type& header_, const segment_header_type& header, const uint8_t*& out_format_per_track_data, const uint8_t*& out_range_data, const uint8_t*& out_animated_data) const
			{
				const uint8_t* segment_data = header.segment_data.add_to(this);

				const uint8_t* format_per_track_data = segment_data;

				const uint8_t* range_data = align_to(format_per_track_data + num_animated_variable_sub_tracks, 2);
				const uint32_t range_data_size = get_segment_range_data_size(header_);

				const uint8_t* animated_data = align_to(range_data + range_data_size, 4);

				out_format_per_track_data = format_per_track_data;
				out_range_data = range_data;
				out_animated_data = animated_data;
			}
		};

		//////////////////////////////////////////////////////////////////////////
		// How much error each frame contributes to at most
		// Frames that cannot be removed have infinite error (e.g. first and last frame of the clip)
		// Note: old structure used prior to ACL 2.1
		struct frame_contributing_error
		{
			uint32_t index;		// Segment relative frame index
			float error;		// Contributing error
		};

		//////////////////////////////////////////////////////////////////////////
		// Keyframe stripping related metadata information for each keyframe
		struct keyframe_stripping_metadata_t
		{
			// Clip relative keyframe index, from 0 to num clip keyframes
			uint32_t keyframe_index = 0;

			// Segment index this keyframe belongs to, from 0 to num clip segments
			uint32_t segment_index = 0;

			// In which order to strip keyframes, from 0 to num clip keyframes, ~0 if we cannot strip this keyframe
			uint32_t stripping_index = 0;

			// How much error remains if this keyframe is removed, inf if we cannot strip this keyframe
			float stripping_error = 0.0F;

			// Whether or not the error at every track is below its precision threshold if this keyframe is removed
			uint8_t is_keyframe_trivial = false;

			keyframe_stripping_metadata_t() = default;
			keyframe_stripping_metadata_t(uint32_t keyframe_index_, uint32_t segment_index_, uint32_t stripping_index_, float stripping_error_, bool is_keyframe_trivial_)
				: keyframe_index(keyframe_index_)
				, segment_index(segment_index_)
				, stripping_index(stripping_index_)
				, stripping_error(stripping_error_)
				, is_keyframe_trivial(is_keyframe_trivial_)
			{}
		};

		// Header for optional track metadata, must be at least 15 bytes
		struct optional_metadata_header
		{
			ptr_offset32<char>						track_list_name;
			ptr_offset32<uint32_t>					track_name_offsets;
			ptr_offset32<uint32_t>					parent_track_indices;
			ptr_offset32<uint8_t>					track_descriptions;

			// In ACL 2.0, the contributing error is of type frame_contributing_error and is sorted by segment
			// Each keyframe of segment 0, followed by segment 1, etc and each segment is sorted by the stripping error
			// In ACL 2.1, the contributing error is of type keyframe_stripping_metadata_t and is sorted in
			// stripping order
			ptr_offset32<uint8_t>					contributing_error;

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			char*									get_track_list_name(compressed_tracks& tracks) { return track_list_name.safe_add_to(&tracks); }
			const char*								get_track_list_name(const compressed_tracks& tracks) const { return track_list_name.safe_add_to(&tracks); }
			uint32_t*								get_track_name_offsets(compressed_tracks& tracks) { return track_name_offsets.safe_add_to(&tracks); }
			const uint32_t*							get_track_name_offsets(const compressed_tracks& tracks) const { return track_name_offsets.safe_add_to(&tracks); }
			uint32_t*								get_parent_track_indices(compressed_tracks& tracks) { return parent_track_indices.safe_add_to(&tracks); }
			const uint32_t*							get_parent_track_indices(const compressed_tracks& tracks) const { return parent_track_indices.safe_add_to(&tracks); }
			uint8_t*								get_track_descriptions(compressed_tracks& tracks) { return track_descriptions.safe_add_to(&tracks); }
			const uint8_t*							get_track_descriptions(const compressed_tracks& tracks) const { return track_descriptions.safe_add_to(&tracks); }
			uint8_t*								get_contributing_error(compressed_tracks& tracks) { return contributing_error.safe_add_to(&tracks); }
			const uint8_t*							get_contributing_error(const compressed_tracks& tracks) const { return contributing_error.safe_add_to(&tracks); }
		};

		static_assert(sizeof(optional_metadata_header) >= 15, "Optional metadata must be at least 15 bytes");

		//////////////////////////////////////////////////////////////////////////
		// Runtime metadata has the following layout:
		// [ database_runtime_clip_header, database_runtime_segment_header+, database_runtime_clip_header, database_runtime_segment_header+, ... ]
		// Each clip header is followed by a list of segment headers, one for each segment contained in the clip.
		// The pattern repeats for every clip contained in the database.

		// Header for runtime database segments
		struct database_runtime_segment_header
		{
			// Can't copy or move due to atomic
			database_runtime_segment_header(const database_runtime_segment_header&) = delete;
			database_runtime_segment_header& operator=(const database_runtime_segment_header&) = delete;

			// Each segment can be split into at most 3 tiers with tier 0 being in the compressed clip itself.
			// As such, each segment can be split into at most 2 tiers within the database, each with it's own
			// chunk. Each segment contains at most 32 samples. Tiers are sorted in order from most important
			// to least important and as such should stream in that order.

			// For thread safety reasons when streaming in asynchronously, we use a 64 bit atomic value per tier.
			// This ensures that when we read and write to it, both the offset and the indices are updated in lock
			// step. This avoids the need for fences on 64 bit systems.
			// Each tier value contains: (sample offset << 32) | sample indices
			// Sample indices is a bit set of which sample indices are stored in our chunk
			// Sample offset to the data. Zero if the data isn't used or streamed in. Relative to start of bulk data.
			std::atomic<uint64_t>			tier_metadata[2];
		};

		// Header for runtime database clips, 8 byte alignment to match database_runtime_segment_header
		struct alignas(8) database_runtime_clip_header
		{
			// Hash of the compressed clip stored in this entry
			uint32_t						clip_hash;

			uint32_t						padding;

			// Segment headers follow in memory

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			database_runtime_segment_header*			get_segment_headers() { return add_offset_to_ptr<database_runtime_segment_header>(this, sizeof(database_runtime_clip_header)); }
			const database_runtime_segment_header*		get_segment_headers() const { return add_offset_to_ptr<const database_runtime_segment_header>(this, sizeof(database_runtime_clip_header)); }
		};

		//////////////////////////////////////////////////////////////////////////
		// Chunk data has the following layout:
		// [ database_chunk_header, database_chunk_segment_header+, sample data ... ]
		// Each chunk starts with a header for itself and one header per segment it contains.
		// Segments might belong to different clips within the same chunk.
		// The actual sample data follows afterwards.

		// Header for compressed database chunk segment header
		struct database_chunk_segment_header
		{
			// Hash of the compressed clip stored in this segment
			uint32_t										clip_hash;

			// Bit set of which sample indices are stored in this chunk.
			uint32_t										sample_indices;

			// Offset in the chunk where the segment sample data begins. Relative to start of bulk data.
			ptr_offset32<uint8_t>							samples_offset;

			// Offset of the runtime clip header to update when we stream in/out
			ptr_offset32<database_runtime_clip_header>		clip_header_offset;

			// Offset of the runtime segment header to update when we stream in/out
			ptr_offset32<database_runtime_segment_header>	segment_header_offset;

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			database_runtime_clip_header*					get_clip_header(void* base) const { return clip_header_offset.add_to(base); }
			const database_runtime_clip_header*				get_clip_header(const void* base) const { return clip_header_offset.add_to(base); }

			database_runtime_segment_header*				get_segment_header(void* base) const { return segment_header_offset.add_to(base); }
			const database_runtime_segment_header*			get_segment_header(const void* base) const { return segment_header_offset.add_to(base); }
		};

		static_assert(alignof(database_chunk_segment_header), "Alignment must be 4 bytes");

		// Header for compressed database bulk data chunks
		struct database_chunk_header
		{
			// Each chunk contains multiple segments and is at most 1 MB in size.

			// Chunk index.
			uint32_t						index;

			// Chunk size in bytes
			uint32_t						size;

			// Number of segments stored in this chunk.
			uint32_t						num_segments;

			// Chunk segment headers and sample data follows in memory

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			database_chunk_segment_header*			get_segment_headers() { return add_offset_to_ptr<database_chunk_segment_header>(this, sizeof(database_chunk_header)); }
			const database_chunk_segment_header*	get_segment_headers() const { return add_offset_to_ptr<const database_chunk_segment_header>(this, sizeof(database_chunk_header)); }
		};

		static_assert((sizeof(database_chunk_header) % 4) == 0, "Header size must be a multiple of 4 bytes");

		//////////////////////////////////////////////////////////////////////////
		// Standalone database metadata headers

		// Header for compressed database chunk descriptions
		struct database_chunk_description
		{
			// Size in bytes of this chunk.
			uint32_t								size;

			// Offset in bulk data for this chunk, relative to the start of the bulk data.
			ptr_offset32<database_chunk_header>		offset;

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			database_chunk_header*					get_chunk_header(void* base) const { return offset.add_to(base); }
			const database_chunk_header*			get_chunk_header(const void* base) const { return offset.add_to(base); }
		};

		struct database_clip_metadata
		{
			// Hash of the compressed clip stored in this entry
			uint32_t										clip_hash;

			// Offset of the runtime clip header to update when we stream in/out
			ptr_offset32<database_runtime_clip_header>		clip_header_offset;

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			database_runtime_clip_header*					get_clip_header(void* base) const { return clip_header_offset.add_to(base); }
			const database_runtime_clip_header*				get_clip_header(const void* base) const { return clip_header_offset.add_to(base); }
		};

		// Header for 'compressed_database'
		// We use arrays so we can index with (tier - 1) as our index
		// Index 0 = medium importance tier, index 1 = low importance
		struct database_header
		{
			// Serialization tag used to distinguish raw buffer types.
			uint32_t						tag;

			// Serialization version used to compress the database.
			compressed_tracks_version16		version;

			// Misc packed data.
			uint16_t						misc_packed;

			// Number of chunks stored in the bulk data for each tier.
			uint32_t						num_chunks[k_num_database_tiers];

			// Max chunk size contained within
			uint32_t						max_chunk_size;

			// Number of clips stored in the database.
			uint32_t						num_clips;

			// Number of segments stored in the database.
			uint32_t						num_segments;

			// Offset to a list of clip metadata contained in this database.
			ptr_offset32<database_clip_metadata>	clip_metadata_offset;

			// Size in bytes of the bulk data for each tier.
			uint32_t						bulk_data_size[k_num_database_tiers];

			// Offset to the bulk data for each tier (optional, omitted if not inline).
			ptr_offset32<uint8_t>			bulk_data_offset[k_num_database_tiers];

			// Hash of the bulk data for each tier.
			uint32_t						bulk_data_hash[k_num_database_tiers];

			// Chunk descriptions follow in memory

			//////////////////////////////////////////////////////////////////////////
			// Accessors for 'misc_packed'

			// Listed from LSB:
			// Bit 0: is bulk data inline?
			// Bits [1, 16): unused (15 bits)

			bool get_is_bulk_data_inline() const { return (misc_packed & (1 << 0)) != 0; }
			void set_is_bulk_data_inline(bool is_inline) { misc_packed = static_cast<uint16_t>((misc_packed & ~(static_cast<uint16_t>(1) << 0)) | (static_cast<uint16_t>(is_inline) << 0)); }

			//////////////////////////////////////////////////////////////////////////
			// Utility functions that return pointers from their respective offsets.

			// Follows the header
			database_chunk_description*				get_chunk_descriptions_medium() { return add_offset_to_ptr<database_chunk_description>(this, align_to(sizeof(database_header), 4)); }
			const database_chunk_description*		get_chunk_descriptions_medium() const { return add_offset_to_ptr<const database_chunk_description>(this, align_to(sizeof(database_header), 4)); }

			// Follows the medium descriptions
			database_chunk_description*				get_chunk_descriptions_low() { return add_offset_to_ptr<database_chunk_description>(this, align_to(align_to(sizeof(database_header), 4) + num_chunks[0] * sizeof(database_chunk_description), 4)); }
			const database_chunk_description*		get_chunk_descriptions_low() const { return add_offset_to_ptr<const database_chunk_description>(this, align_to(align_to(sizeof(database_header), 4) + num_chunks[0] * sizeof(database_chunk_description), 4)); }

			database_clip_metadata*					get_clip_metadatas() { return clip_metadata_offset.add_to(this); }
			const database_clip_metadata*			get_clip_metadatas() const { return clip_metadata_offset.add_to(this); }

			uint8_t*								get_bulk_data_medium() { return bulk_data_offset[0].safe_add_to(this); }
			const uint8_t*							get_bulk_data_medium() const { return bulk_data_offset[0].safe_add_to(this); }

			uint8_t*								get_bulk_data_low() { return bulk_data_offset[1].safe_add_to(this); }
			const uint8_t*							get_bulk_data_low() const { return bulk_data_offset[1].safe_add_to(this); }
		};
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_FILE_PRAGMA_POP
