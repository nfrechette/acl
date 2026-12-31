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
#include <acl/compression/convert.h>
#include <acl/compression/track_array.h>
#include <acl/core/ansi_allocator.h>
#include <acl/core/impl/debug_track_writer.h>
#include <acl/decompression/decompress.h>

#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <utility>
#include <vector>

using namespace acl;
using namespace acl::acl_impl;

namespace
{
	// The sample rate is 4.0, the samples are at 0.0, 0.25, 0.5, and 0.75.
	// Sample 0 and 1 are constant, sample 2 and 3 are linear.
	constexpr uint32_t k_num_samples = 4;
	constexpr double k_sample_rate = 4.0;
	const float k_sample_values[k_num_samples] = { 1.0F, 5.0F, 2.0F, 8.0F };

	constexpr float k_value_threshold = 0.001F;

	struct sample_test_case
	{
		double sample_time;
		sample_rounding_policy rounding_policy;
		float expected_value;
	};

	// The sample times are not on a sample. At a sample time, the ceil policy selects the next sample.
	const sample_test_case k_test_cases[] =
	{
		// Between sample 0 (constant) and 1, alpha = 0.4
		{ 0.1, sample_rounding_policy::none, 1.0F },
		{ 0.1, sample_rounding_policy::floor, 1.0F },
		{ 0.1, sample_rounding_policy::ceil, 5.0F },
		{ 0.1, sample_rounding_policy::nearest, 1.0F },

		// Between sample 0 (constant) and 1, alpha = 0.8
		{ 0.2, sample_rounding_policy::none, 1.0F },
		{ 0.2, sample_rounding_policy::floor, 1.0F },
		{ 0.2, sample_rounding_policy::ceil, 5.0F },
		{ 0.2, sample_rounding_policy::nearest, 5.0F },

		// Between sample 1 (constant) and 2, alpha = 0.6
		{ 0.4, sample_rounding_policy::none, 5.0F },
		{ 0.4, sample_rounding_policy::floor, 5.0F },
		{ 0.4, sample_rounding_policy::ceil, 2.0F },
		{ 0.4, sample_rounding_policy::nearest, 2.0F },

		// Between sample 2 (linear) and 3, alpha = 0.4
		{ 0.6, sample_rounding_policy::none, 4.4F },
		{ 0.6, sample_rounding_policy::floor, 2.0F },
		{ 0.6, sample_rounding_policy::ceil, 8.0F },
		{ 0.6, sample_rounding_policy::nearest, 2.0F },
	};

	inline void set_sample(track_extended_sample_t<float>& sample, sample_interpolator_t interpolator, float value)
	{
		sample.interpolator = interpolator;
		sample.value = value;
	}

	inline void set_sample(track_extended_sample_t<rtm::float4f>& sample, sample_interpolator_t interpolator, float value)
	{
		sample.interpolator = interpolator;
		sample.value = { value, value * 2.0F, value * 3.0F, value * 4.0F };
	}

	// Returns true if the track value is near the expected value.
	// With float4f, component N must be near (expected_value * (N + 1)).
	inline bool is_value_near(const debug_track_writer& writer, track_type8 track_type, uint32_t track_index, float expected_value)
	{
		if (track_type == track_type8::float1f)
			return rtm::scalar_near_equal(writer.read_float1(track_index), expected_value, k_value_threshold);

		const rtm::vector4f expected = rtm::vector_set(expected_value, expected_value * 2.0F, expected_value * 3.0F, expected_value * 4.0F);
		return rtm::vector_all_near_equal(writer.read_float4(track_index), expected, k_value_threshold);
	}

	// Sets the rounding policy of a writer.
	// A writer without support for a per track rounding policy uses the policy of the seek.
	inline void set_rounding_policy(debug_track_writer& /*writer*/, sample_rounding_policy /*rounding_policy*/) {}
	inline void set_rounding_policy(debug_track_writer_per_track_rounding& writer, sample_rounding_policy rounding_policy) { writer.rounding_policy = rounding_policy; }

	// Track 0 is animated, track 1 is constant
	constexpr uint32_t k_num_tracks = 2;
	constexpr float k_constant_track_value = 3.0F;

	template<class decompression_settings_type, class track_writer_type>
	void validate_extended_samples(iallocator& allocator, const track_array& raw_tracks, const compressed_tracks& tracks, bool use_per_track_rounding)
	{
		const track_type8 track_type = raw_tracks.get_track_type();

		decompression_context<decompression_settings_type> context;
		REQUIRE(context.initialize(tracks));

		track_writer_type raw_tracks_writer(allocator, track_type, k_num_tracks);
		track_writer_type raw_track_writer(allocator, track_type, k_num_tracks);
		track_writer_type lossy_tracks_writer(allocator, track_type, k_num_tracks);
		track_writer_type lossy_track_writer(allocator, track_type, k_num_tracks);

		for (const sample_test_case& test_case : k_test_cases)
		{
			INFO("sample time: " << test_case.sample_time << ", rounding policy: " << static_cast<int>(test_case.rounding_policy));

			// With a per track rounding policy, the seek uses 'per_track' and the writer sets the policy
			const sample_rounding_policy seek_rounding_policy = use_per_track_rounding ? sample_rounding_policy::per_track : test_case.rounding_policy;

			set_rounding_policy(raw_tracks_writer, test_case.rounding_policy);
			set_rounding_policy(raw_track_writer, test_case.rounding_policy);
			set_rounding_policy(lossy_tracks_writer, test_case.rounding_policy);
			set_rounding_policy(lossy_track_writer, test_case.rounding_policy);

			raw_tracks.sample_tracks(test_case.sample_time, seek_rounding_policy, raw_tracks_writer);

			context.seek(test_case.sample_time, seek_rounding_policy);
			context.decompress_tracks(lossy_tracks_writer);

			for (uint32_t track_index = 0; track_index < k_num_tracks; ++track_index)
			{
				INFO("track index: " << track_index);

				raw_tracks.sample_track(track_index, test_case.sample_time, seek_rounding_policy, raw_track_writer);
				context.decompress_track(track_index, lossy_track_writer);

				const float expected_value = track_index == 0 ? test_case.expected_value : k_constant_track_value;

				CHECK(is_value_near(raw_tracks_writer, track_type, track_index, expected_value));
				CHECK(is_value_near(raw_track_writer, track_type, track_index, expected_value));
				CHECK(is_value_near(lossy_tracks_writer, track_type, track_index, expected_value));
				CHECK(is_value_near(lossy_track_writer, track_type, track_index, expected_value));
			}
		}
	}

	template<class track_array_type>
	void test_extended_samples()
	{
		using track_type = typename track_array_type::track_member_type;

		ansi_allocator allocator;

		track_desc_scalarf desc0;
		desc0.output_index = 0;
		desc0.precision = 0.0001F;

		track_type track0 = track_type::make_reserve(desc0, allocator, k_num_samples, k_sample_rate);
		set_sample(track0[0], sample_interpolator_t::constant, k_sample_values[0]);
		set_sample(track0[1], sample_interpolator_t::constant, k_sample_values[1]);
		set_sample(track0[2], sample_interpolator_t::linear, k_sample_values[2]);
		set_sample(track0[3], sample_interpolator_t::linear, k_sample_values[3]);

		track_desc_scalarf desc1 = desc0;
		desc1.output_index = 1;

		track_type track1 = track_type::make_reserve(desc1, allocator, k_num_samples, k_sample_rate);
		for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			set_sample(track1[sample_index], sample_interpolator_t::constant, k_constant_track_value);

		track_array_type raw_tracks(allocator, k_num_tracks);
		raw_tracks[0] = std::move(track0);
		raw_tracks[1] = std::move(track1);

		// The variable format tests the extended samples with a variable bit rate
		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		const error_result result = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
		REQUIRE(result.empty());
		REQUIRE(tracks != nullptr);

		const track_metadata* per_track_metadata = get_scalar_tracks_header(*tracks).get_track_metadata();
		CHECK(tracks->has_extended_samples());
		CHECK(per_track_metadata[0].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed);
		CHECK(per_track_metadata[0].get_bit_rate() != 0);

		// A constant track has no animated data, thus it does not need sample interpolators
		CHECK(per_track_metadata[1].get_sample_interpolation_mode() == sample_interpolation_mode_t::linear);
		CHECK(per_track_metadata[1].get_bit_rate() == 0);

		// The animated track must use a variable bit rate, not the raw bit rate
		CHECK(!is_raw_bit_rate(per_track_metadata[0].get_bit_rate()));

		// The default settings do not support a per track rounding policy
		validate_extended_samples<default_scalar_decompression_settings, debug_track_writer>(allocator, raw_tracks, *tracks, false);

		// The debug settings support a per track rounding policy
		validate_extended_samples<debug_scalar_decompression_settings, debug_track_writer>(allocator, raw_tracks, *tracks, false);
		validate_extended_samples<debug_scalar_decompression_settings, debug_track_writer_per_track_rounding>(allocator, raw_tracks, *tracks, true);

		allocator.deallocate(tracks, tracks->get_size());
	}

	inline bool is_sample_value_equal(float value, float expected_value)
	{
		return value == expected_value;
	}

	inline bool is_sample_value_equal(const rtm::float4f& value, const rtm::float4f& expected_value)
	{
		return value.x == expected_value.x && value.y == expected_value.y && value.z == expected_value.z && value.w == expected_value.w;
	}

	template<class track_array_type>
	void test_extended_samples_conversion()
	{
		using typed_track = typename track_array_type::track_member_type;

		ansi_allocator allocator;

		// Track 0: each sample is linear, track 1: each sample is constant, track 2: both interpolators
		constexpr uint32_t num_tracks = 3;
		const sample_interpolator_t interpolators[num_tracks][k_num_samples] =
		{
			{ sample_interpolator_t::linear, sample_interpolator_t::linear, sample_interpolator_t::linear, sample_interpolator_t::linear },
			{ sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::constant },
			{ sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::linear, sample_interpolator_t::linear },
		};

		track_array_type raw_tracks(allocator, num_tracks);
		for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
		{
			track_desc_scalarf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;

			typed_track track_ = typed_track::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
				set_sample(track_[sample_index], interpolators[track_index][sample_index], k_sample_values[sample_index] + float(track_index));

			raw_tracks[track_index] = std::move(track_);
		}

		// Raw tracks -> compressed tracks
		compressed_tracks* tracks = nullptr;
		REQUIRE(convert_track_list(allocator, raw_tracks, tracks).empty());
		REQUIRE(tracks != nullptr);

		const track_metadata* per_track_metadata = get_scalar_tracks_header(*tracks).get_track_metadata();
		CHECK(per_track_metadata[0].get_sample_interpolation_mode() == sample_interpolation_mode_t::linear);
		CHECK(per_track_metadata[1].get_sample_interpolation_mode() == sample_interpolation_mode_t::constant);
		CHECK(per_track_metadata[2].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed);

		// Compressed tracks -> raw tracks, each sample must keep its interpolator and its exact value
		track_array converted_tracks;
		REQUIRE(convert_track_list(allocator, *tracks, converted_tracks).empty());
		REQUIRE(converted_tracks.get_num_tracks() == num_tracks);

		for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
		{
			INFO("track index: " << track_index);

			REQUIRE(converted_tracks[track_index].get_interpolator() == track_interpolator_t::extended);

			const typed_track& raw_track = raw_tracks[track_index];
			const typed_track& converted_track = track_cast<typed_track>(converted_tracks[track_index]);
			REQUIRE(converted_track.get_num_samples() == k_num_samples);

			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				INFO("sample index: " << sample_index);

				CHECK(converted_track[sample_index].interpolator == raw_track[sample_index].interpolator);
				CHECK(is_sample_value_equal(converted_track[sample_index].value, raw_track[sample_index].value));
			}
		}

		allocator.deallocate(tracks, tracks->get_size());
	}

	// With the wrap policy, the last sample interpolates to the first sample.
	// The interval from the last sample (0.75) to the first sample is [0.75, 1.0).
	// Track 0: the last sample is constant, track 1: the last sample is linear, track 2: each sample is constant.
	// The value of track N is (sample value + N * 10.0).
	constexpr uint32_t k_num_wrap_tracks = 3;
	constexpr float k_wrap_track_offset = 10.0F;

	const sample_interpolator_t k_wrap_interpolators[k_num_wrap_tracks][k_num_samples] =
	{
		{ sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::linear, sample_interpolator_t::constant },
		{ sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::linear, sample_interpolator_t::linear },
		{ sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::constant, sample_interpolator_t::constant },
	};

	struct wrap_test_case
	{
		double sample_time;
		sample_rounding_policy rounding_policy;
		float expected_values[k_num_wrap_tracks];	// Without the track offset
	};

	const wrap_test_case k_wrap_test_cases[] =
	{
		// Between sample 2 and 3, alpha = 0.4. Only track 2 is constant.
		{ 0.6, sample_rounding_policy::none, { 4.4F, 4.4F, 2.0F } },
		{ 0.6, sample_rounding_policy::floor, { 2.0F, 2.0F, 2.0F } },
		{ 0.6, sample_rounding_policy::ceil, { 8.0F, 8.0F, 8.0F } },
		{ 0.6, sample_rounding_policy::nearest, { 2.0F, 2.0F, 2.0F } },

		// Between sample 3 and sample 0, alpha = 0.4
		{ 0.85, sample_rounding_policy::none, { 8.0F, 5.2F, 8.0F } },
		{ 0.85, sample_rounding_policy::floor, { 8.0F, 8.0F, 8.0F } },
		{ 0.85, sample_rounding_policy::ceil, { 1.0F, 1.0F, 1.0F } },
		{ 0.85, sample_rounding_policy::nearest, { 8.0F, 8.0F, 8.0F } },

		// Between sample 3 and sample 0, alpha = 0.8
		{ 0.95, sample_rounding_policy::none, { 8.0F, 2.4F, 8.0F } },
		{ 0.95, sample_rounding_policy::floor, { 8.0F, 8.0F, 8.0F } },
		{ 0.95, sample_rounding_policy::ceil, { 1.0F, 1.0F, 1.0F } },
		{ 0.95, sample_rounding_policy::nearest, { 1.0F, 1.0F, 1.0F } },
	};

	template<class decompression_settings_type, class track_writer_type>
	void validate_extended_samples_wrap(iallocator& allocator, const track_array& raw_tracks, const compressed_tracks& tracks, bool use_per_track_rounding)
	{
		const track_type8 track_type = raw_tracks.get_track_type();

		decompression_context<decompression_settings_type> context;
		REQUIRE(context.initialize(tracks));

		track_writer_type raw_tracks_writer(allocator, track_type, k_num_wrap_tracks);
		track_writer_type lossy_tracks_writer(allocator, track_type, k_num_wrap_tracks);

		for (const wrap_test_case& test_case : k_wrap_test_cases)
		{
			INFO("sample time: " << test_case.sample_time << ", rounding policy: " << static_cast<int>(test_case.rounding_policy));

			// With a per track rounding policy, the seek uses 'per_track' and the writer sets the policy
			const sample_rounding_policy seek_rounding_policy = use_per_track_rounding ? sample_rounding_policy::per_track : test_case.rounding_policy;

			set_rounding_policy(raw_tracks_writer, test_case.rounding_policy);
			set_rounding_policy(lossy_tracks_writer, test_case.rounding_policy);

			raw_tracks.sample_tracks(test_case.sample_time, seek_rounding_policy, raw_tracks_writer);

			context.seek(test_case.sample_time, seek_rounding_policy);
			context.decompress_tracks(lossy_tracks_writer);

			for (uint32_t track_index = 0; track_index < k_num_wrap_tracks; ++track_index)
			{
				INFO("track index: " << track_index);

				const float expected_value = test_case.expected_values[track_index] + float(track_index) * k_wrap_track_offset;

				CHECK(is_value_near(raw_tracks_writer, track_type, track_index, expected_value));
				CHECK(is_value_near(lossy_tracks_writer, track_type, track_index, expected_value));
			}
		}
	}

	template<class track_array_type>
	void test_extended_samples_wrap()
	{
		using typed_track = typename track_array_type::track_member_type;

		ansi_allocator allocator;

		track_array_type raw_tracks(allocator, k_num_wrap_tracks);
		for (uint32_t track_index = 0; track_index < k_num_wrap_tracks; ++track_index)
		{
			track_desc_scalarf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;

			typed_track track_ = typed_track::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				const float value = k_sample_values[sample_index] + float(track_index) * k_wrap_track_offset;
				set_sample(track_[sample_index], k_wrap_interpolators[track_index][sample_index], value);
			}

			raw_tracks[track_index] = std::move(track_);
		}

		raw_tracks.set_looping_policy(sample_looping_policy::wrap);

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		const error_result result = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
		REQUIRE(result.empty());
		REQUIRE(tracks != nullptr);

		CHECK(tracks->get_looping_policy() == sample_looping_policy::wrap);

		const track_metadata* per_track_metadata = get_scalar_tracks_header(*tracks).get_track_metadata();
		CHECK(per_track_metadata[0].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed);
		CHECK(per_track_metadata[1].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed);
		CHECK(per_track_metadata[2].get_sample_interpolation_mode() == sample_interpolation_mode_t::constant);

		validate_extended_samples_wrap<default_scalar_decompression_settings, debug_track_writer>(allocator, raw_tracks, *tracks, false);
		validate_extended_samples_wrap<debug_scalar_decompression_settings, debug_track_writer_per_track_rounding>(allocator, raw_tracks, *tracks, true);

		allocator.deallocate(tracks, tracks->get_size());
	}

	// Returns true if the two writers have near values for a track
	inline bool are_values_near(const debug_track_writer& writer0, const debug_track_writer& writer1, track_type8 track_type, uint32_t track_index)
	{
		if (track_type == track_type8::float1f)
			return rtm::scalar_near_equal(writer0.read_float1(track_index), writer1.read_float1(track_index), k_value_threshold);

		return rtm::vector_all_near_equal(writer0.read_float4(track_index), writer1.read_float4(track_index), k_value_threshold);
	}

	struct mode_test_case
	{
		const char* name;
		sample_looping_policy looping_policy;
		float values[k_num_samples];
		sample_interpolator_t interpolators[k_num_samples];
		sample_interpolation_mode_t expected_mode;
	};

	constexpr sample_interpolator_t k_c = sample_interpolator_t::constant;
	constexpr sample_interpolator_t k_l = sample_interpolator_t::linear;

	const mode_test_case k_mode_test_cases[] =
	{
		// Without the wrap policy, no interval follows the last sample
		{ "last sample, clamp", sample_looping_policy::clamp, { 1.0F, 5.0F, 2.0F, 8.0F }, { k_c, k_c, k_c, k_l }, sample_interpolation_mode_t::constant },
		{ "last sample, non-looping", sample_looping_policy::non_looping, { 1.0F, 5.0F, 2.0F, 8.0F }, { k_l, k_l, k_l, k_c }, sample_interpolation_mode_t::linear },

		// With the wrap policy, the last sample interpolates to the first sample
		{ "last sample, wrap", sample_looping_policy::wrap, { 1.0F, 5.0F, 2.0F, 8.0F }, { k_c, k_c, k_c, k_l }, sample_interpolation_mode_t::mixed },

		// When the next sample has the same value, the interpolator has no effect
		{ "equal values, linear sample", sample_looping_policy::clamp, { 1.0F, 5.0F, 5.0F, 8.0F }, { k_c, k_l, k_c, k_c }, sample_interpolation_mode_t::constant },
		{ "equal values, constant sample", sample_looping_policy::clamp, { 1.0F, 5.0F, 5.0F, 8.0F }, { k_l, k_c, k_l, k_l }, sample_interpolation_mode_t::linear },

		// When we wrap, the last sample and the first sample have the same value
		{ "equal values, wrap", sample_looping_policy::wrap, { 1.0F, 5.0F, 2.0F, 1.0F }, { k_c, k_c, k_c, k_l }, sample_interpolation_mode_t::constant },

		// Each interpolator has an effect
		{ "mixed", sample_looping_policy::clamp, { 1.0F, 5.0F, 2.0F, 8.0F }, { k_l, k_c, k_l, k_c }, sample_interpolation_mode_t::mixed },
	};

	constexpr sample_rounding_policy k_rounding_policies[] =
	{
		sample_rounding_policy::none,
		sample_rounding_policy::floor,
		sample_rounding_policy::ceil,
		sample_rounding_policy::nearest,
	};

	template<class track_array_type>
	void test_extended_samples_mode()
	{
		using typed_track = typename track_array_type::track_member_type;

		ansi_allocator allocator;

		for (const mode_test_case& test_case : k_mode_test_cases)
		{
			INFO("test case: " << test_case.name);

			track_desc_scalarf desc;
			desc.output_index = 0;
			desc.precision = 0.0001F;

			typed_track track_ = typed_track::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
				set_sample(track_[sample_index], test_case.interpolators[sample_index], test_case.values[sample_index]);

			track_array_type raw_tracks(allocator, 1);
			raw_tracks[0] = std::move(track_);
			raw_tracks.set_looping_policy(test_case.looping_policy);

			const compression_settings settings = get_default_compression_settings();
			output_stats stats;
			compressed_tracks* tracks = nullptr;
			const error_result result = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
			REQUIRE(result.empty());
			REQUIRE(tracks != nullptr);

			const track_metadata* per_track_metadata = get_scalar_tracks_header(*tracks).get_track_metadata();
			CHECK(per_track_metadata[0].get_sample_interpolation_mode() == test_case.expected_mode);

			// Only a track with a linear mode has no extended samples
			CHECK(tracks->has_extended_samples() == (test_case.expected_mode != sample_interpolation_mode_t::linear));

			// The output must not change: the decompressed values must match the raw values
			const track_type8 track_type = raw_tracks.get_track_type();
			debug_track_writer raw_writer(allocator, track_type, 1);
			debug_track_writer lossy_writer(allocator, track_type, 1);

			decompression_context<default_scalar_decompression_settings> context;
			REQUIRE(context.initialize(*tracks));

			const double duration = raw_tracks.get_finite_duration();
			const uint32_t num_sample_times = 41;
			for (uint32_t sample_time_index = 0; sample_time_index < num_sample_times; ++sample_time_index)
			{
				const double sample_time = rtm::scalar_min(duration * double(sample_time_index) / double(num_sample_times - 1), duration);

				for (sample_rounding_policy rounding_policy : k_rounding_policies)
				{
					INFO("sample time: " << sample_time << ", rounding policy: " << static_cast<int>(rounding_policy));

					raw_tracks.sample_tracks(sample_time, rounding_policy, raw_writer);

					context.seek(sample_time, rounding_policy);
					context.decompress_tracks(lossy_writer);

					CHECK(are_values_near(raw_writer, lossy_writer, track_type, 0));
				}
			}

			allocator.deallocate(tracks, tracks->get_size());
		}
	}
}

TEST_CASE("extended samples float1f", "[compression][extended_samples]")
{
	test_extended_samples<track_array_float1f_ex>();
}

TEST_CASE("extended samples float4f", "[compression][extended_samples]")
{
	test_extended_samples<track_array_float4f_ex>();
}

TEST_CASE("extended samples conversion float1f", "[compression][extended_samples]")
{
	test_extended_samples_conversion<track_array_float1f_ex>();
}

TEST_CASE("extended samples conversion float4f", "[compression][extended_samples]")
{
	test_extended_samples_conversion<track_array_float4f_ex>();
}

TEST_CASE("extended samples wrap float1f", "[compression][extended_samples]")
{
	test_extended_samples_wrap<track_array_float1f_ex>();
}

TEST_CASE("extended samples wrap float4f", "[compression][extended_samples]")
{
	test_extended_samples_wrap<track_array_float4f_ex>();
}

TEST_CASE("extended samples mode float1f", "[compression][extended_samples]")
{
	test_extended_samples_mode<track_array_float1f_ex>();
}

TEST_CASE("extended samples mode float4f", "[compression][extended_samples]")
{
	test_extended_samples_mode<track_array_float4f_ex>();
}

TEST_CASE("has_extended_samples transform tracks", "[compression][extended_samples]")
{
	ansi_allocator allocator;

	track_desc_transformf desc;
	desc.output_index = 0;

	track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
	for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
		track_[sample_index] = rtm::vqv_identity();

	track_array_vqvf raw_tracks(allocator, 1);
	raw_tracks[0] = std::move(track_);

	const compression_settings settings = get_default_compression_settings();
	output_stats stats;
	compressed_tracks* tracks = nullptr;
	const error_result result = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
	REQUIRE(result.empty());
	REQUIRE(tracks != nullptr);

	CHECK(!tracks->has_extended_samples());

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("extended samples constant steps on exact frame times", "[compression][extended_samples]")
{
	ansi_allocator allocator;

	// 64 samples at 30 Hz: frame 63 (the last sample) rounds down to 62.9999962 in float.
	// 16 samples at 30000 / 1001 Hz: frames 1, 2, 4, ... round down in float.
	const struct
	{
		uint32_t num_samples;
		double sample_rate;
	} configs[] =
	{
		{ 64, 30.0 },
		{ 16, 30000.0 / 1001.0 },
	};

	for (const auto& config : configs)
	{
		INFO("num_samples: " << config.num_samples << ", sample_rate: " << config.sample_rate);

		track_desc_scalarf desc0;
		desc0.output_index = 0;
		desc0.precision = 0.0001F;

		track_desc_scalarf desc1 = desc0;
		desc1.output_index = 1;

		// Track 0 is constant on each sample, track 1 is linear on each sample
		track_float1f_ex track0 = track_float1f_ex::make_reserve(desc0, allocator, config.num_samples, config.sample_rate);
		track_float1f_ex track1 = track_float1f_ex::make_reserve(desc1, allocator, config.num_samples, config.sample_rate);
		for (uint32_t sample_index = 0; sample_index < config.num_samples; ++sample_index)
		{
			const float value = float(sample_index) * 2.0F + 1.0F;
			set_sample(track0[sample_index], sample_interpolator_t::constant, value);
			set_sample(track1[sample_index], sample_interpolator_t::linear, value);
		}

		track_array_float1f_ex raw_tracks(allocator, 2);
		raw_tracks[0] = std::move(track0);
		raw_tracks[1] = std::move(track1);

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		const error_result result = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
		REQUIRE(result.empty());
		REQUIRE(tracks != nullptr);
		CHECK(tracks->has_extended_samples());

		decompression_context<default_scalar_decompression_settings> context;
		REQUIRE(context.initialize(*tracks));

		decompression_context<debug_scalar_decompression_settings> debug_context;
		REQUIRE(debug_context.initialize(*tracks));

		debug_track_writer raw_tracks_writer(allocator, track_type8::float1f, 2);
		debug_track_writer raw_track_writer(allocator, track_type8::float1f, 2);
		debug_track_writer lossy_tracks_writer(allocator, track_type8::float1f, 2);
		debug_track_writer lossy_track_writer(allocator, track_type8::float1f, 2);
		debug_track_writer_per_track_rounding per_track_writer(allocator, track_type8::float1f, 2);
		per_track_writer.rounding_policy = sample_rounding_policy::none;

		const double duration = tracks->get_finite_duration();

		for (uint32_t sample_index = 0; sample_index < config.num_samples; ++sample_index)
		{
			INFO("sample_index: " << sample_index);

			const double sample_time = rtm::scalar_min(double(sample_index) / config.sample_rate, duration);
			const float expected_value = float(sample_index) * 2.0F + 1.0F;

			raw_tracks.sample_tracks(sample_time, sample_rounding_policy::none, raw_tracks_writer);
			raw_tracks.sample_track(0, sample_time, sample_rounding_policy::none, raw_track_writer);

			context.seek(sample_time, sample_rounding_policy::none);
			context.decompress_tracks(lossy_tracks_writer);
			context.decompress_track(0, lossy_track_writer);

			debug_context.seek(sample_time, sample_rounding_policy::per_track);
			debug_context.decompress_tracks(per_track_writer);

			CHECK(rtm::scalar_near_equal(raw_tracks_writer.read_float1(0), expected_value, k_value_threshold));
			CHECK(rtm::scalar_near_equal(raw_track_writer.read_float1(0), expected_value, k_value_threshold));
			CHECK(rtm::scalar_near_equal(lossy_tracks_writer.read_float1(0), expected_value, k_value_threshold));
			CHECK(rtm::scalar_near_equal(lossy_track_writer.read_float1(0), expected_value, k_value_threshold));
			CHECK(rtm::scalar_near_equal(per_track_writer.read_float1(0), expected_value, k_value_threshold));

			// Track 1 (linear) must also stay near the sample value
			CHECK(rtm::scalar_near_equal(lossy_tracks_writer.read_float1(1), expected_value, k_value_threshold));

			// A time genuinely before the step must hold the previous sample value
			if (sample_index > 0)
			{
				const double before_time = (double(sample_index) - 0.01) / config.sample_rate;
				const float previous_value = float(sample_index - 1) * 2.0F + 1.0F;

				raw_tracks.sample_tracks(before_time, sample_rounding_policy::none, raw_tracks_writer);
				context.seek(before_time, sample_rounding_policy::none);
				context.decompress_tracks(lossy_tracks_writer);

				CHECK(rtm::scalar_near_equal(raw_tracks_writer.read_float1(0), previous_value, k_value_threshold));
				CHECK(rtm::scalar_near_equal(lossy_tracks_writer.read_float1(0), previous_value, k_value_threshold));
			}
		}

		// Past duration clamps to the last sample and must return it
		const double past_duration = duration + 1.0;
		const float last_value = float(config.num_samples - 1) * 2.0F + 1.0F;

		raw_tracks.sample_tracks(past_duration, sample_rounding_policy::none, raw_tracks_writer);
		raw_tracks.sample_track(0, past_duration, sample_rounding_policy::none, raw_track_writer);
		context.seek(past_duration, sample_rounding_policy::none);
		context.decompress_tracks(lossy_tracks_writer);
		context.decompress_track(0, lossy_track_writer);

		CHECK(rtm::scalar_near_equal(raw_tracks_writer.read_float1(0), last_value, k_value_threshold));
		CHECK(rtm::scalar_near_equal(raw_track_writer.read_float1(0), last_value, k_value_threshold));
		CHECK(rtm::scalar_near_equal(lossy_tracks_writer.read_float1(0), last_value, k_value_threshold));
		CHECK(rtm::scalar_near_equal(lossy_track_writer.read_float1(0), last_value, k_value_threshold));

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("extended samples wrap at duration with double precision", "[compression][extended_samples]")
{
	ansi_allocator allocator;

	// 63 samples at 30 Hz with wrap: duration is 63.0 / 30.0, whose product is 62.9999962.
	constexpr uint32_t num_samples = 63;
	constexpr double sample_rate = 30.0;

	track_desc_scalarf desc;
	desc.output_index = 0;
	desc.precision = 0.0001F;

	track_float1f_ex track_ = track_float1f_ex::make_reserve(desc, allocator, num_samples, sample_rate);
	for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
		set_sample(track_[sample_index], sample_interpolator_t::constant, float(sample_index) + 1.0F);

	track_array_float1f_ex raw_tracks(allocator, 1);
	raw_tracks[0] = std::move(track_);
	raw_tracks.set_looping_policy(sample_looping_policy::wrap);

	const compression_settings settings = get_default_compression_settings();
	output_stats stats;
	compressed_tracks* tracks = nullptr;
	const error_result result = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
	REQUIRE(result.empty());
	REQUIRE(tracks != nullptr);
	CHECK(tracks->get_looping_policy() == sample_looping_policy::wrap);

	decompression_context<default_scalar_decompression_settings> context;
	REQUIRE(context.initialize(*tracks));

	debug_track_writer raw_writer(allocator, track_type8::float1f, 1);
	debug_track_writer lossy_writer(allocator, track_type8::float1f, 1);
	debug_track_writer lossy_track_writer(allocator, track_type8::float1f, 1);

	const double duration = tracks->get_finite_duration();
	const float first_value = 1.0F;

	raw_tracks.sample_tracks(duration, sample_rounding_policy::none, raw_writer);
	context.seek(duration, sample_rounding_policy::none);
	context.decompress_tracks(lossy_writer);
	context.decompress_track(0, lossy_track_writer);

	CHECK(rtm::scalar_near_equal(raw_writer.read_float1(0), first_value, k_value_threshold));
	CHECK(rtm::scalar_near_equal(lossy_writer.read_float1(0), first_value, k_value_threshold));
	CHECK(rtm::scalar_near_equal(lossy_track_writer.read_float1(0), first_value, k_value_threshold));

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("find_constant_interpolation_alpha exact and fractional", "[core][utils]")
{
	CHECK(find_constant_interpolation_alpha(0.0F, sample_rounding_policy::none) == 0.0F);
	CHECK(find_constant_interpolation_alpha(0.5F, sample_rounding_policy::none) == 0.0F);
	CHECK(find_constant_interpolation_alpha(0.99999994F, sample_rounding_policy::none) == 0.0F);
	CHECK(find_constant_interpolation_alpha(1.0F, sample_rounding_policy::none) == 1.0F);
	CHECK(find_constant_interpolation_alpha(1.0F, sample_rounding_policy::ceil) == 1.0F);
	CHECK(find_constant_interpolation_alpha(0.0F, sample_rounding_policy::floor) == 0.0F);
	CHECK(find_constant_interpolation_alpha(1.0F, sample_rounding_policy::nearest) == 1.0F);
}

TEST_CASE("constant samples at exact frame times and NTSC rate", "[compression][extended_samples]")
{
	ansi_allocator allocator;

	const double sample_rates[] = { 25.0, 30.0, 30000.0 / 1001.0 };
	const uint32_t num_samples = 64;

	for (double sample_rate : sample_rates)
	{
		track_desc_scalarf desc;
		desc.output_index = 0;
		desc.precision = 0.0001F;

		track_float1f_ex track_ = track_float1f_ex::make_reserve(desc, allocator, num_samples, sample_rate);
		for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
			set_sample(track_[sample_index], sample_interpolator_t::constant, float(sample_index) + 1.0F);

		track_array_float1f_ex raw_tracks(allocator, 1);
		raw_tracks[0] = std::move(track_);

		const compression_settings settings = get_default_compression_settings();
		output_stats stats;
		compressed_tracks* tracks = nullptr;
		REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
		REQUIRE(tracks != nullptr);
		CHECK(tracks->get_sample_rate() == sample_rate);

		decompression_context<default_scalar_decompression_settings> context;
		REQUIRE(context.initialize(*tracks));

		debug_track_writer writer(allocator, track_type8::float1f, 1);
		for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
		{
			const double sample_time = double(sample_index) / sample_rate;
			context.seek(sample_time, sample_rounding_policy::none);
			context.decompress_tracks(writer);
			CHECK(rtm::scalar_near_equal(writer.read_float1(0), float(sample_index) + 1.0F, k_value_threshold));
		}

		// Past duration clamps to the last sample.
		context.seek(tracks->get_finite_duration() + 1.0, sample_rounding_policy::none);
		context.decompress_tracks(writer);
		CHECK(rtm::scalar_near_equal(writer.read_float1(0), float(num_samples), k_value_threshold));

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("legacy v02_02_00 tracks_header backward compatibility", "[core][utils]")
{
	struct v22_decompression_settings : public default_scalar_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
	};

	ansi_allocator allocator;

	const uint32_t num_samples = 16;
	const float sample_rate = 30.0F;

	track_desc_scalarf desc;
	desc.output_index = 0;
	desc.precision = 0.0001F;

	track_float1f track_ = track_float1f::make_reserve(desc, allocator, num_samples, sample_rate);
	for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
		track_[sample_index] = float(sample_index) + 1.0F;

	track_array_float1f raw_tracks(allocator, 1);
	raw_tracks[0] = std::move(track_);

	const compression_settings settings = get_default_compression_settings();
	output_stats stats;
	compressed_tracks* tracks = nullptr;
	REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
	REQUIRE(tracks != nullptr);

	// Rewrite scalar animated samples from LE to BE, rewrite tracks_header to v02_02_00, and recompute the buffer hash.
	uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
	acl_impl::tracks_header_v2_t v2_header = {};
	std::memcpy(&v2_header, raw_bytes + sizeof(acl_impl::raw_buffer_header), sizeof(v2_header));
	const track_type8 track_type = v2_header.get_track_type();
	const uint32_t num_tracks = v2_header.num_tracks;
	const uint32_t header_num_samples = v2_header.num_samples;
	const float header_sample_rate = float(v2_header.get_sample_rate());

	{
		const acl_impl::scalar_tracks_header& scalar_header = acl_impl::get_scalar_tracks_header(*tracks);
		const acl_impl::track_metadata* metadata = scalar_header.get_track_metadata();
		uint8_t* animated_data = const_cast<uint8_t*>(scalar_header.get_track_animated_values());
		const uint32_t num_components = get_track_num_sample_elements(track_type);

		uint64_t total_bits = 0U;
		for (uint32_t sample_index = 0U; sample_index < header_num_samples; ++sample_index)
		{
			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				const uint8_t bit_rate = metadata[track_index].get_bit_rate();
				if (bit_rate == 0U)
					continue;
				if (metadata[track_index].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed)
					total_bits += acl_impl::k_num_sample_interpolator_bits;
				total_bits += uint64_t(acl_impl::get_num_bits_at_bit_rate(bit_rate)) * num_components;
			}
		}

		const uint32_t animated_byte_size = align_to(uint32_t(total_bits), 8U) / 8U;
		if (animated_byte_size != 0U)
		{
			std::vector<uint8_t> be_animated(animated_byte_size, 0U);
			uint64_t bit_offset = 0U;
			for (uint32_t sample_index = 0U; sample_index < header_num_samples; ++sample_index)
			{
				for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
				{
					const uint8_t bit_rate = metadata[track_index].get_bit_rate();
					if (bit_rate == 0U)
						continue;
					if (metadata[track_index].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed)
					{
						uint32_t value = 0U;
						memcpy_bits_le(&value, 0U, animated_data, bit_offset, acl_impl::k_num_sample_interpolator_bits);
						uint32_t value_be = byte_swap(value << (32U - acl_impl::k_num_sample_interpolator_bits));
						memcpy_bits_be(be_animated.data(), bit_offset, &value_be, 0U, acl_impl::k_num_sample_interpolator_bits);
						bit_offset += acl_impl::k_num_sample_interpolator_bits;
					}
					const uint32_t num_bits = acl_impl::get_num_bits_at_bit_rate(bit_rate);
					for (uint32_t comp = 0U; comp < num_components; ++comp)
					{
						uint32_t value = 0U;
						memcpy_bits_le(&value, 0U, animated_data, bit_offset, num_bits);
						uint32_t value_be = byte_swap(value << (32U - num_bits));
						memcpy_bits_be(be_animated.data(), bit_offset, &value_be, 0U, num_bits);
						bit_offset += num_bits;
					}
				}
			}
			std::memcpy(animated_data, be_animated.data(), animated_byte_size);
		}
	}

	acl_impl::tracks_header_v1_t v1_header = {};
	v1_header.tag = v2_header.tag;
	v1_header.version = compressed_tracks_version16::v02_02_00;
	v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
	v1_header.track_type = track_type;
	v1_header.num_tracks = num_tracks;
	v1_header.num_samples = header_num_samples;
	v1_header.sample_rate = header_sample_rate;
	v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
	std::memcpy(raw_bytes + sizeof(acl_impl::raw_buffer_header), &v1_header, sizeof(v1_header));

	acl_impl::raw_buffer_header* buf_header = reinterpret_cast<acl_impl::raw_buffer_header*>(raw_bytes);
	buf_header->hash = hash32(raw_bytes + sizeof(acl_impl::raw_buffer_header), buf_header->size - sizeof(acl_impl::raw_buffer_header));

	CHECK(tracks->is_valid(true).empty());
	CHECK(tracks->get_version() == compressed_tracks_version16::v02_02_00);
	CHECK(tracks->get_algorithm_type() == algorithm_type8::uniformly_sampled);
	CHECK(tracks->get_track_type() == track_type);
	CHECK(tracks->get_num_tracks() == num_tracks);
	CHECK(tracks->get_num_samples_per_track() == header_num_samples);
	CHECK(tracks->get_sample_rate() == double(header_sample_rate));

	decompression_context<default_scalar_decompression_settings> any_ctx;
	REQUIRE(any_ctx.initialize(*tracks));
	decompression_context<v22_decompression_settings> v22_ctx;
	REQUIRE(v22_ctx.initialize(*tracks));

	debug_track_writer writer_any(allocator, track_type8::float1f, 1);
	debug_track_writer writer_v22(allocator, track_type8::float1f, 1);
	for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
	{
		const double sample_time = double(sample_index) / double(header_sample_rate);
		any_ctx.seek(sample_time, sample_rounding_policy::none);
		any_ctx.decompress_tracks(writer_any);
		v22_ctx.seek(sample_time, sample_rounding_policy::none);
		v22_ctx.decompress_tracks(writer_v22);
		CHECK(rtm::scalar_near_equal(writer_any.read_float1(0), float(sample_index) + 1.0F, k_value_threshold));
		CHECK(rtm::scalar_near_equal(writer_v22.read_float1(0), float(sample_index) + 1.0F, k_value_threshold));
	}

	// Verify relocated() keeps the cached sample_rate and continues to sample accurately.
	uint8_t* relocated_bytes = allocate_type_array_aligned<uint8_t>(allocator, tracks->get_size(), alignof(compressed_tracks));
	std::memcpy(relocated_bytes, tracks, tracks->get_size());
	const compressed_tracks* relocated_tracks = reinterpret_cast<const compressed_tracks*>(relocated_bytes);
	REQUIRE(any_ctx.relocated(*relocated_tracks));
	REQUIRE(v22_ctx.relocated(*relocated_tracks));
	const double last_time = relocated_tracks->get_finite_duration();
	any_ctx.seek(last_time, sample_rounding_policy::none);
	any_ctx.decompress_tracks(writer_any);
	v22_ctx.seek(last_time, sample_rounding_policy::none);
	v22_ctx.decompress_tracks(writer_v22);
	CHECK(rtm::scalar_near_equal(writer_any.read_float1(0), float(num_samples), k_value_threshold));
	CHECK(rtm::scalar_near_equal(writer_v22.read_float1(0), float(num_samples), k_value_threshold));
	allocator.deallocate(relocated_bytes, tracks->get_size());

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("legacy v02_02_00 transform tracks_header backward compatibility", "[core][utils]")
{
	struct v22_transform_settings : public default_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
	};

	ansi_allocator allocator;

	const uint32_t num_samples = 16;
	const float sample_rate = 30.0F;

	track_desc_transformf desc;
	desc.output_index = 0;
	desc.precision = 0.0001F;

	track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, num_samples, sample_rate);
	for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
	{
		const float t = float(sample_index);
		track_[sample_index] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(t, t * 2.0F, t * 3.0F), rtm::vector_set(1.0F, 1.0F, 1.0F));
	}

	track_array_vqvf raw_tracks(allocator, 1);
	raw_tracks[0] = std::move(track_);

	const compression_settings settings = get_default_compression_settings();
	output_stats stats;
	compressed_tracks* tracks = nullptr;
	REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
	REQUIRE(tracks != nullptr);

	// Rewrite animated samples from LE to BE, sub-track types to MSB-first, tracks_header to v02_02_00, and recompute the buffer hash.
	uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
	acl_impl::tracks_header_v2_t v2_header = {};
	std::memcpy(&v2_header, raw_bytes + sizeof(acl_impl::raw_buffer_header), sizeof(v2_header));
	const track_type8 track_type = v2_header.get_track_type();
	const uint32_t num_tracks = v2_header.num_tracks;
	const uint32_t header_num_samples = v2_header.num_samples;
	const float header_sample_rate = float(v2_header.get_sample_rate());

	acl_impl::transform_tracks_header& transform_header = acl_impl::get_transform_tracks_header(*tracks);
	{
		const uint32_t num_rot = transform_header.num_animated_rotation_sub_tracks;
		const uint32_t num_rot_padded = align_to(num_rot, 4U);
		const uint32_t num_trans = transform_header.num_animated_translation_sub_tracks;
		const uint32_t num_scale = transform_header.num_animated_scale_sub_tracks;

		acl_impl::segment_header& seg = transform_header.get_segment_headers()[0];
		uint8_t* format_per_track_data = nullptr;
		uint8_t* range_data = nullptr;
		uint8_t* animated_data = nullptr;
		transform_header.get_segment_data(v2_header, seg, format_per_track_data, range_data, animated_data);

		const uint32_t pose_bit_size = seg.animated_pose_bit_size;
		const uint32_t animated_byte_size = align_to(pose_bit_size * header_num_samples, 8U) / 8U;
		if (animated_byte_size != 0U)
		{
			std::vector<uint8_t> be_animated(animated_byte_size, 0U);
			uint64_t bit_offset = 0U;
			for (uint32_t sample_index = 0U; sample_index < header_num_samples; ++sample_index)
			{
				const uint8_t* fmt_ptr = format_per_track_data;
				for (uint32_t i = 0U; i < num_rot; ++i)
				{
					uint32_t bits = fmt_ptr[i] & 0x1FU;
					if (bits == 31U)
						bits = 32U;
					if (bits != 0U)
					{
						for (uint32_t c = 0U; c < 3U; ++c)
						{
							uint32_t value = 0U;
							memcpy_bits_le(&value, 0U, animated_data, bit_offset, bits);
							uint32_t value_be = byte_swap(value << (32U - bits));
							memcpy_bits_be(be_animated.data(), bit_offset, &value_be, 0U, bits);
							bit_offset += bits;
						}
					}
				}
				fmt_ptr += num_rot_padded;

				for (uint32_t i = 0U; i < num_trans; ++i)
				{
					uint32_t bits = fmt_ptr[i];
					if (bits == 31U)
						bits = 32U;
					if (bits != 0U)
					{
						for (uint32_t c = 0U; c < 3U; ++c)
						{
							uint32_t value = 0U;
							memcpy_bits_le(&value, 0U, animated_data, bit_offset, bits);
							uint32_t value_be = byte_swap(value << (32U - bits));
							memcpy_bits_be(be_animated.data(), bit_offset, &value_be, 0U, bits);
							bit_offset += bits;
						}
					}
				}
				fmt_ptr += num_trans;

				for (uint32_t i = 0U; i < num_scale; ++i)
				{
					uint32_t bits = fmt_ptr[i];
					if (bits == 31U)
						bits = 32U;
					if (bits != 0U)
					{
						for (uint32_t c = 0U; c < 3U; ++c)
						{
							uint32_t value = 0U;
							memcpy_bits_le(&value, 0U, animated_data, bit_offset, bits);
							uint32_t value_be = byte_swap(value << (32U - bits));
							memcpy_bits_be(be_animated.data(), bit_offset, &value_be, 0U, bits);
							bit_offset += bits;
						}
					}
				}
			}
			std::memcpy(animated_data, be_animated.data(), animated_byte_size);
		}
	}
	const uint32_t num_sub_tracks_per_bone = v2_header.get_has_scale() ? 3U : 2U;
	const uint32_t num_sub_track_entries = ((num_tracks + acl_impl::k_num_sub_tracks_per_packed_entry - 1U) / acl_impl::k_num_sub_tracks_per_packed_entry) * num_sub_tracks_per_bone;
	acl_impl::packed_sub_track_types* sub_track_types = transform_header.get_sub_track_types();
	for (uint32_t entry_index = 0U; entry_index < num_sub_track_entries; ++entry_index)
		sub_track_types[entry_index].types = acl_impl::reverse_packed_sub_track_types(sub_track_types[entry_index].types);

	acl_impl::tracks_header_v1_t v1_header = {};
	v1_header.tag = v2_header.tag;
	v1_header.version = compressed_tracks_version16::v02_02_00;
	v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
	v1_header.track_type = track_type;
	v1_header.num_tracks = num_tracks;
	v1_header.num_samples = header_num_samples;
	v1_header.sample_rate = header_sample_rate;
	v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
	std::memcpy(raw_bytes + sizeof(acl_impl::raw_buffer_header), &v1_header, sizeof(v1_header));

	acl_impl::raw_buffer_header* buf_header = reinterpret_cast<acl_impl::raw_buffer_header*>(raw_bytes);
	buf_header->hash = hash32(raw_bytes + sizeof(acl_impl::raw_buffer_header), buf_header->size - sizeof(acl_impl::raw_buffer_header));

	CHECK(tracks->is_valid(true).empty());
	CHECK(tracks->get_version() == compressed_tracks_version16::v02_02_00);
	CHECK(tracks->get_algorithm_type() == algorithm_type8::uniformly_sampled);
	CHECK(tracks->get_track_type() == track_type);
	CHECK(tracks->get_num_tracks() == num_tracks);
	CHECK(tracks->get_num_samples_per_track() == header_num_samples);
	CHECK(tracks->get_sample_rate() == double(header_sample_rate));

	decompression_context<default_transform_decompression_settings> any_ctx;
	REQUIRE(any_ctx.initialize(*tracks));
	decompression_context<v22_transform_settings> v22_ctx;
	REQUIRE(v22_ctx.initialize(*tracks));

	debug_track_writer writer_any(allocator, track_type8::vqvf, 1);
	debug_track_writer writer_v22(allocator, track_type8::vqvf, 1);
	for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
	{
		const double sample_time = double(sample_index) / double(header_sample_rate);
		any_ctx.seek(sample_time, sample_rounding_policy::none);
		any_ctx.decompress_tracks(writer_any);
		v22_ctx.seek(sample_time, sample_rounding_policy::none);
		v22_ctx.decompress_tracks(writer_v22);

		const float t = float(sample_index);
		const rtm::vector4f expected = rtm::vector_set(t, t * 2.0F, t * 3.0F);
		CHECK(rtm::vector_all_near_equal3(writer_any.get_vqvf_tracks()[0].translation, expected, k_value_threshold));
		CHECK(rtm::vector_all_near_equal3(writer_v22.get_vqvf_tracks()[0].translation, expected, k_value_threshold));
	}

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("scalar decompression with extended samples disabled", "[compression][extended_samples]")
{
	struct linear_only_settings : public default_scalar_decompression_settings
	{
		static constexpr bool are_extended_samples_supported() { return false; }
		static constexpr bool is_per_track_rounding_supported() { return true; }
	};

	ansi_allocator allocator;

	track_desc_scalarf desc;
	desc.output_index = 0;
	desc.precision = 0.0001F;

	track_float1f track_ = track_float1f::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
	for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
		track_[sample_index] = k_sample_values[sample_index];

	track_array_float1f raw_tracks(allocator, 1);
	raw_tracks[0] = std::move(track_);

	const compression_settings settings = get_default_compression_settings();
	output_stats stats;
	compressed_tracks* tracks = nullptr;
	REQUIRE(compress_track_list(allocator, raw_tracks, settings, tracks, stats).empty());
	REQUIRE(tracks != nullptr);
	CHECK(!tracks->has_extended_samples());

	decompression_context<linear_only_settings> context;
	REQUIRE(context.initialize(*tracks));

	debug_track_writer_per_track_rounding writer(allocator, track_type8::float1f, 1);
	writer.rounding_policy = sample_rounding_policy::none;

	context.seek(0.1, sample_rounding_policy::per_track);
	context.decompress_tracks(writer);
	CHECK(rtm::scalar_near_equal(writer.read_float1(0), 2.6F, k_value_threshold));

	context.decompress_track(0, writer);
	CHECK(rtm::scalar_near_equal(writer.read_float1(0), 2.6F, k_value_threshold));

	allocator.deallocate(tracks, tracks->get_size());
}
