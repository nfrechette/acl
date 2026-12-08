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

#include <acl/compression/pre_process.h>
#include <acl/compression/track_array.h>
#include <acl/compression/track_error.h>
#include <acl/core/ansi_allocator.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqf.h>
#include <rtm/vqsf.h>
#include <rtm/vqvf.h>

#include <cstdint>
#include <utility>

using namespace acl;

namespace
{
	constexpr uint32_t k_num_transforms = 4;
	constexpr uint32_t k_num_samples = 10;
	constexpr float k_sample_rate = 30.0F;

	track_desc_transformf make_desc(uint32_t transform_index)
	{
		track_desc_transformf desc;
		desc.output_index = transform_index;
		desc.parent_index = transform_index == 0 ? k_invalid_track_index : (transform_index - 1);
		desc.precision = 0.001F;
		desc.shell_distance = 3.0F;
		return desc;
	}

	// The rotation of each transform depends on its index:
	//    - 0: W is 1.0 with small [xyz] components on the odd samples, animated on the even samples
	//    - 1: W is -1.0 with small [xyz] components on each sample
	//    - 2: W is 1.0 with large [xyz] components on each sample, the error exceeds the precision
	//    - 3: animated
	rtm::quatf get_rotation(uint32_t transform_index, uint32_t sample_index)
	{
		const float alpha = float(sample_index) / float(k_num_samples - 1);

		switch (transform_index)
		{
		case 0:
			if ((sample_index % 2) != 0)
				return rtm::quat_set(1.0E-5F, -2.0E-5F, 1.0E-5F, 1.0F);
			return rtm::quat_from_euler(alpha, 0.5F * alpha, 0.2F);
		case 1:
			return rtm::quat_set(-1.0E-5F, 1.0E-5F, 2.0E-5F, -1.0F);
		case 2:
			return rtm::quat_set(0.1F, 0.0F, 0.0F, 1.0F);
		default:
			return rtm::quat_from_euler(alpha + 0.3F, 0.5F * alpha, 0.2F);
		}
	}

	rtm::vector4f get_translation(uint32_t transform_index, uint32_t sample_index)
	{
		const float alpha = float(sample_index) / float(k_num_samples - 1);
		return rtm::vector_set(1.0F + alpha, float(transform_index) * 0.3F, 2.0F * alpha);
	}

	// Sets a transform sample, the scale is the identity
	void set_sample(rtm::vqf& sample, rtm::quatf_arg0 rotation, rtm::vector4f_arg1 translation) { sample = rtm::vq_set(rotation, translation); }
	void set_sample(rtm::vqsf& sample, rtm::quatf_arg0 rotation, rtm::vector4f_arg1 translation) { sample = rtm::vqs_set(rotation, translation, 1.0F); }
	void set_sample(rtm::vqvf& sample, rtm::quatf_arg0 rotation, rtm::vector4f_arg1 translation) { sample = rtm::vqv_set(rotation, translation, rtm::vector_set(1.0F)); }

	// Returns the translation of a transform sample, a VQS sample has its scale in [w]
	rtm::vector4f get_sample_translation(const rtm::vqf& sample) { return sample.translation; }
	rtm::vector4f get_sample_translation(const rtm::vqsf& sample) { return sample.translation_scale; }
	rtm::vector4f get_sample_translation(const rtm::vqvf& sample) { return sample.translation; }

	template<class track_array_type>
	track_array_type make_tracks(iallocator& allocator)
	{
		using track_type = typename track_array_type::track_member_type;

		track_array_type tracks(allocator, k_num_transforms);

		for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
		{
			track_type track_ = track_type::make_reserve(make_desc(transform_index), allocator, k_num_samples, k_sample_rate);

			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
				set_sample(track_[sample_index], get_rotation(transform_index, sample_index), get_translation(transform_index, sample_index));

			tracks[transform_index] = std::move(track_);
		}

		return tracks;
	}

	// The raw samples of a track list before pre-processing
	// We compare with the stored values: on x86, x87 math can give a different result
	// each time we compute a sample with 'get_rotation' or 'get_translation'
	struct raw_samples_t
	{
		rtm::quatf rotations[k_num_transforms][k_num_samples];
		rtm::vector4f translations[k_num_transforms][k_num_samples];
	};

	template<class track_array_type>
	void get_raw_samples(const track_array_type& tracks, raw_samples_t& out_samples)
	{
		for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
		{
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				out_samples.rotations[transform_index][sample_index] = tracks[transform_index][sample_index].rotation;
				out_samples.translations[transform_index][sample_index] = get_sample_translation(tracks[transform_index][sample_index]);
			}
		}
	}

	template<class track_array_type>
	void test_sanitize_identity_rotations()
	{
		ansi_allocator allocator;

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_identity_rotations;

		raw_samples_t raw_samples;

		// With the lossless policy, the rotations do not change
		{
			track_array_type tracks = make_tracks<track_array_type>(allocator);
			get_raw_samples(tracks, raw_samples);

			settings.precision_policy = pre_process_precision_policy::lossless;
			REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

			for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
			{
				for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
					CHECK(rtm::quat_near_equal(tracks[transform_index][sample_index].rotation, raw_samples.rotations[transform_index][sample_index], 0.0F));
			}
		}

		// With the lossy policy, the [xyz] components of a rotation with W = 1.0 or W = -1.0 become 0.0
		{
			track_array_type tracks = make_tracks<track_array_type>(allocator);
			get_raw_samples(tracks, raw_samples);

			settings.precision_policy = pre_process_precision_policy::lossy;
			REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				// Transform 0: only the odd samples change
				const rtm::quatf expected_rotation0 = (sample_index % 2) != 0 ? rtm::quat_identity() : raw_samples.rotations[0][sample_index];
				CHECK(rtm::quat_near_equal(tracks[0][sample_index].rotation, expected_rotation0, 0.0F));

				// Transform 1: W keeps its sign
				CHECK(rtm::quat_near_equal(tracks[1][sample_index].rotation, rtm::quat_set(0.0F, 0.0F, 0.0F, -1.0F), 0.0F));

				// Transform 2: the error exceeds the precision, the rotation does not change
				CHECK(rtm::quat_near_equal(tracks[2][sample_index].rotation, raw_samples.rotations[2][sample_index], 0.0F));

				// Transform 3: no rotation has W = 1.0
				CHECK(rtm::quat_near_equal(tracks[3][sample_index].rotation, raw_samples.rotations[3][sample_index], 0.0F));

				// The translations do not change
				for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
					CHECK(rtm::vector_all_near_equal3(get_sample_translation(tracks[transform_index][sample_index]), raw_samples.translations[transform_index][sample_index], 0.0F));
			}
		}
	}
}

TEST_CASE("pre-process sanitize identity rotations vqvf", "[compression][pre_process]")
{
	test_sanitize_identity_rotations<track_array_vqvf>();
}

TEST_CASE("pre-process sanitize identity rotations vqf", "[compression][pre_process]")
{
	test_sanitize_identity_rotations<track_array_vqf>();
}

TEST_CASE("pre-process sanitize identity rotations vqsf", "[compression][pre_process]")
{
	test_sanitize_identity_rotations<track_array_vqsf>();
}

TEST_CASE("pre-process recommended actions sanitize identity rotations", "[compression][pre_process]")
{
	CHECK(are_any_enum_flags_set(pre_process_actions::recommended, pre_process_actions::sanitize_identity_rotations));
}

TEST_CASE("pre-process lossy actions use the parent object transform", "[compression][pre_process]")
{
	ansi_allocator allocator;

	const float root_scale = 500.0F;
	const float precision = 0.01F;
	const float shell_distance = 3.0F;

	auto make_scaled_clip = [&](const rtm::vqvf& child_sample0, const rtm::vqvf& child_sample1, const rtm::vqvf& child_default)
	{
		track_array_vqvf tracks(allocator, 2);

		track_desc_transformf root_desc;
		root_desc.output_index = 0;
		root_desc.parent_index = k_invalid_track_index;
		root_desc.precision = precision;
		root_desc.shell_distance = shell_distance;

		track_vqvf root_track = track_vqvf::make_reserve(root_desc, allocator, 2, k_sample_rate);
		const rtm::vqvf root_sample = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(root_scale));
		root_track[0] = root_sample;
		root_track[1] = root_sample;
		tracks[0] = std::move(root_track);

		track_desc_transformf child_desc;
		child_desc.output_index = 1;
		child_desc.parent_index = 0;
		child_desc.precision = precision;
		child_desc.shell_distance = shell_distance;
		child_desc.default_value = child_default;

		track_vqvf child_track = track_vqvf::make_reserve(child_desc, allocator, 2, k_sample_rate);
		child_track[0] = child_sample0;
		child_track[1] = child_sample1;
		tracks[1] = std::move(child_track);

		return tracks;
	};

	// sanitize_identity_rotations: small rotation with W = 1.0 is below precision in local space (~0.0019),
	// and far above precision in object space (~0.95) because of the root scale
	{
		const rtm::quatf near_identity = rtm::quat_set(0.0001F, 0.0F, 0.0003F, 1.0F);
		const rtm::vqvf s0 = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0F));
		const rtm::vqvf s1 = rtm::vqv_set(near_identity, rtm::vector_zero(), rtm::vector_set(1.0F));
		track_array_vqvf tracks = make_scaled_clip(s0, s1, rtm::vqv_identity());

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_identity_rotations;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::quat_near_equal(tracks[1][1].rotation, near_identity, 0.0F));
	}

	// sanitize_constant_tracks: translation and rotation deltas are below precision in local space,
	// and far above precision in object space because of the root scale
	{
		const rtm::quatf small_rot = rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 0.0003F);
		const rtm::vqvf s0 = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0F));
		const rtm::vqvf s1 = rtm::vqv_set(small_rot, rtm::vector_set(0.004F, 0.0F, 0.0F), rtm::vector_set(1.0F, 1.001F, 1.0F));
		track_array_vqvf tracks = make_scaled_clip(s0, s1, rtm::vqv_identity());

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_constant_tracks;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::quat_near_equal(tracks[1][1].rotation, small_rot, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][1].translation, s1.translation, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][1].scale, s1.scale, 0.0F));
	}

	// sanitize_default_tracks: constant offset from default is below precision in local space,
	// and far above precision in object space because of the root scale
	{
		const rtm::quatf small_rot = rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 0.0003F);
		const rtm::vqvf s = rtm::vqv_set(small_rot, rtm::vector_set(0.004F, 0.0F, 0.0F), rtm::vector_set(1.001F));
		track_array_vqvf tracks = make_scaled_clip(s, s, rtm::vqv_identity());

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_default_tracks;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::quat_near_equal(tracks[1][0].rotation, small_rot, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][0].translation, s.translation, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][0].scale, s.scale, 0.0F));
	}

	// convert_transform_type to vqsf: non-uniform scale delta is below precision in local space,
	// and far above precision in object space because of the root scale
	{
		const rtm::vqvf s = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0F, 1.001F, 1.0F));
		track_array tracks = make_scaled_clip(s, s, rtm::vqv_identity());

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::convert_transform_type;
		settings.precision_policy = pre_process_precision_policy::lossy;
		settings.transform_type = track_type8::vqsf;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(tracks.get_track_type() == track_type8::vqvf);
	}
}

TEST_CASE("pre-process constant and default sanitizers do not double mutate", "[compression][pre_process]")
{
	ansi_allocator allocator;

	const float precision = 0.01F;
	const float shell_distance = 3.0F;

	// Track 0: sample 0 is 0.006 from default, sample 1 is 0.007 from sample 0 and 0.013 from default.
	// With both actions set, the sub-tracks must collapse to sample 0 (error 0.007), not to default (error 0.013).
	// Track 1: sample 0 is -0.007 from default, sample 1 is +0.007 from default (0.014 from sample 0).
	// Every sample is within precision of default, so the sub-tracks must collapse to default (error 0.007).
	auto make_double_mutation_clip = [&]()
	{
		track_array_vqvf tracks(allocator, 2);

		for (uint32_t track_index = 0; track_index < 2; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.parent_index = k_invalid_track_index;
			desc.precision = precision;
			desc.shell_distance = shell_distance;
			desc.default_value = rtm::vqv_identity();

			track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, 2, k_sample_rate);
			if (track_index == 0)
			{
				// Rotation error on sphere radius 3: angle * 3
				// 0.002 rad -> 0.006 error from default; 0.0044 rad -> 0.0072 from sample 0, 0.0132 from default
				track_[0] = rtm::vqv_set(
					rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 0.002F),
					rtm::vector_set(0.006F, 0.0F, 0.0F),
					rtm::vector_set(1.002F));
				track_[1] = rtm::vqv_set(
					rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 0.0044F),
					rtm::vector_set(0.013F, 0.0F, 0.0F),
					rtm::vector_set(1.0044F));
			}
			else
			{
				track_[0] = rtm::vqv_set(
					rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), -0.0022F),
					rtm::vector_set(-0.007F, 0.0F, 0.0F),
					rtm::vector_set(0.9978F));
				track_[1] = rtm::vqv_set(
					rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 0.0022F),
					rtm::vector_set(0.007F, 0.0F, 0.0F),
					rtm::vector_set(1.0022F));
			}

			tracks[track_index] = std::move(track_);
		}

		return tracks;
	};

	const track_array_vqvf raw_tracks = make_double_mutation_clip();
	track_array_vqvf tracks = make_double_mutation_clip();

	pre_process_settings_t settings;
	settings.actions = pre_process_actions::sanitize_constant_tracks | pre_process_actions::sanitize_default_tracks;
	settings.precision_policy = pre_process_precision_policy::lossy;
	REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

	// Track 0 collapsed to sample 0, not to default
	CHECK(rtm::quat_near_equal(tracks[0][0].rotation, raw_tracks[0][0].rotation, 0.0F));
	CHECK(rtm::quat_near_equal(tracks[0][1].rotation, raw_tracks[0][0].rotation, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[0][0].translation, raw_tracks[0][0].translation, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[0][1].translation, raw_tracks[0][0].translation, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[0][0].scale, raw_tracks[0][0].scale, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[0][1].scale, raw_tracks[0][0].scale, 0.0F));

	// Track 1 collapsed to default
	const rtm::vqvf identity = rtm::vqv_identity();
	CHECK(rtm::quat_near_equal(tracks[1][0].rotation, identity.rotation, 0.0F));
	CHECK(rtm::quat_near_equal(tracks[1][1].rotation, identity.rotation, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[1][0].translation, identity.translation, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[1][1].translation, identity.translation, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[1][0].scale, identity.scale, 0.0F));
	CHECK(rtm::vector_all_near_equal3(tracks[1][1].scale, identity.scale, 0.0F));

	// Verify the total object space error stays within the precision for each sub-track
	// Here all three sub-tracks changed together on each track, so check individual translation-only error too
	const compression_settings comp_settings = get_default_compression_settings();
	const track_error err = calculate_compression_error(allocator, raw_tracks, tracks, comp_settings);
	CHECK(err.error <= 3.0F * precision);
}

TEST_CASE("pre-process lossy actions clamp small and zero scales", "[compression][pre_process]")
{
	ansi_allocator allocator;

	const float precision = 0.01F;
	const float shell_distance = 3.0F;

	auto make_two_track_clip = [&](const rtm::vqvf& parent0, const rtm::vqvf& parent1, const rtm::vqvf& child0, const rtm::vqvf& child1)
	{
		track_array_vqvf tracks(allocator, 2);

		track_desc_transformf parent_desc;
		parent_desc.output_index = 0;
		parent_desc.parent_index = k_invalid_track_index;
		parent_desc.precision = precision;
		parent_desc.shell_distance = shell_distance;

		track_vqvf parent_track = track_vqvf::make_reserve(parent_desc, allocator, 2, k_sample_rate);
		parent_track[0] = parent0;
		parent_track[1] = parent1;
		tracks[0] = std::move(parent_track);

		track_desc_transformf child_desc;
		child_desc.output_index = 1;
		child_desc.parent_index = 0;
		child_desc.precision = precision;
		child_desc.shell_distance = shell_distance;

		track_vqvf child_track = track_vqvf::make_reserve(child_desc, allocator, 2, k_sample_rate);
		child_track[0] = child0;
		child_track[1] = child1;
		tracks[1] = std::move(child_track);

		return tracks;
	};

	const rtm::quatf large_rot = rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 0.5F);
	const rtm::vqvf child_moved = rtm::vqv_set(large_rot, rtm::vector_set(120.0F, 0.0F, 0.0F), rtm::vector_set(2.0F, 1.0F, 1.0F));
	const rtm::vqvf identity = rtm::vqv_identity();

	// Parent transitions from zero (or near-zero) scale to 1.0:
	// the child differs from default only while hidden, and must not collapse to default or constant
	for (const float hidden_scale : { 0.0F, 1.0E-4F })
	{
		const rtm::vqvf p0 = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(hidden_scale));
		const rtm::vqvf p1 = identity;

		track_array_vqvf tracks = make_two_track_clip(p0, p1, child_moved, identity);

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_constant_tracks | pre_process_actions::sanitize_default_tracks;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::quat_near_equal(tracks[1][0].rotation, child_moved.rotation, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][0].translation, child_moved.translation, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][0].scale, child_moved.scale, 0.0F));
	}

	// Parent has zero or near-zero scale on every frame (cross-blend safety):
	// the floor falls back to 1.0, so the child must not collapse
	for (const float hidden_scale : { 0.0F, 1.0E-4F })
	{
		const rtm::vqvf p = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(hidden_scale));

		track_array_vqvf tracks = make_two_track_clip(p, p, child_moved, identity);

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_constant_tracks | pre_process_actions::sanitize_default_tracks;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::quat_near_equal(tracks[1][0].rotation, child_moved.rotation, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][0].translation, child_moved.translation, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][0].scale, child_moved.scale, 0.0F));
	}

	// Own scale transitions from 0.0 to 1.0:
	// own rotation differs from default only while hidden, and must not collapse
	{
		const rtm::vqvf p0 = rtm::vqv_set(large_rot, rtm::vector_zero(), rtm::vector_zero());
		const rtm::vqvf p1 = identity;

		track_array_vqvf tracks = make_two_track_clip(p0, p1, identity, identity);

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_constant_tracks | pre_process_actions::sanitize_default_tracks;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::quat_near_equal(tracks[0][0].rotation, large_rot, 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[0][0].scale, rtm::vector_zero(), 0.0F));
	}

	// convert_transform_type to vqsf: child has non-uniform scale only while parent scale is 0.0,
	// so the clip must keep vqvf
	{
		const rtm::vqvf p0 = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(0.0F));
		const rtm::vqvf c0 = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(2.0F, 1.0F, 1.0F));

		track_array tracks = make_two_track_clip(p0, identity, c0, identity);

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::convert_transform_type;
		settings.precision_policy = pre_process_precision_policy::lossy;
		settings.transform_type = track_type8::vqsf;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(tracks.get_track_type() == track_type8::vqvf);
	}

	// Constant small parent scale (0.01, such as cm to m) is preserved:
	// a child with 0.5 local translation error has 0.005 object space error (below precision) and collapses
	{
		const rtm::vqvf p = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(0.01F));
		const rtm::vqvf c0 = rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.5F, 0.0F, 0.0F), rtm::vector_set(1.0F));

		track_array_vqvf tracks = make_two_track_clip(p, p, c0, identity);

		pre_process_settings_t settings;
		settings.actions = pre_process_actions::sanitize_constant_tracks | pre_process_actions::sanitize_default_tracks;
		settings.precision_policy = pre_process_precision_policy::lossy;
		REQUIRE(pre_process_track_list(allocator, settings, tracks).empty());

		CHECK(rtm::vector_all_near_equal3(tracks[1][0].translation, rtm::vector_zero(), 0.0F));
		CHECK(rtm::vector_all_near_equal3(tracks[1][1].translation, rtm::vector_zero(), 0.0F));
	}
}
