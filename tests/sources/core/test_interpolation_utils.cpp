////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2018 Nicholas Frechette & Animation Compression Library contributors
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

#include <acl/core/interpolation_utils.h>
#include <acl/core/impl/compressed_headers.h>
#include <rtm/scalard.h>
#include <rtm/scalarf.h>

#include <cmath>
#include <limits>

using namespace acl;
using namespace rtm;

TEST_CASE("interpolation utils", "[core][utils]")
{
	const float error_threshold = 1.0E-6F;

	{
		// Clamped looping policy
		uint32_t key0;
		uint32_t key1;
		float alpha;
		find_linear_interpolation_samples_with_duration(31, 1.0, 0.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 1);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 1.0 / 30.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 1);
		CHECK(key1 == 2);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 2.5 / 30.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.5F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 1.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 30);
		CHECK(key1 == 30);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 2.5 / 30.0, sample_rounding_policy::floor, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 2.5 / 30.0, sample_rounding_policy::ceil, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 2.4 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(31, 1.0, 2.6 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		// Test a static pose
		find_linear_interpolation_samples_with_duration(1, 0.0, 0.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 0.0, 0.0, sample_rounding_policy::floor, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 0.0, 0.0, sample_rounding_policy::ceil, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 0.0, 0.0, sample_rounding_policy::nearest, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));
	}

	{
		// Wrapping looping policy
		uint32_t key0;
		uint32_t key1;
		float alpha;
		find_linear_interpolation_samples_with_duration(30, 1.0, 0.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 1);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 1.0 / 30.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 1);
		CHECK(key1 == 2);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 2.5 / 30.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.5F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 1.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 2.5 / 30.0, sample_rounding_policy::floor, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 2.5 / 30.0, sample_rounding_policy::ceil, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 2.4 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(30, 1.0, 2.6 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		// Test a static pose
		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 0.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 0.0, sample_rounding_policy::floor, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 0.0, sample_rounding_policy::ceil, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 0.0, sample_rounding_policy::nearest, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		// When we wrap, even a static pose has some duration
		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 1.0 / 30.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK((scalar_near_equal(alpha, 0.0F, error_threshold) || scalar_near_equal(alpha, 1.0F, error_threshold)));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 0.5 / 30.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.5F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 1.0 / 30.0, sample_rounding_policy::floor, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 1.0 / 30.0, sample_rounding_policy::ceil, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_duration(1, 1.0 / 30.0, 1.0 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK((scalar_near_equal(alpha, 0.0F, error_threshold) || scalar_near_equal(alpha, 1.0F, error_threshold)));
	}

	//////////////////////////////////////////////////////////////////////////

	{
		// Clamped looping policy
		uint32_t key0;
		uint32_t key1;
		float alpha;
		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 0.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 1);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 1.0 / 30.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 1);
		CHECK(key1 == 2);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 2.5 / 30.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.5F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 1.0, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 30);
		CHECK(key1 == 30);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 2.5 / 30.0, sample_rounding_policy::floor, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 2.5 / 30.0, sample_rounding_policy::ceil, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 2.4 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(31, 30.0, 2.6 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::clamp, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));
	}

	{
		// Wrapping looping policy
		uint32_t key0;
		uint32_t key1;
		float alpha;
		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 0.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 1);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 1.0 / 30.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 1);
		CHECK(key1 == 2);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 2.5 / 30.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.5F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 1.0, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 0);
		CHECK(key1 == 0);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 2.5 / 30.0, sample_rounding_policy::floor, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 2.5 / 30.0, sample_rounding_policy::ceil, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 2.4 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 0.0F, error_threshold));

		find_linear_interpolation_samples_with_sample_rate(30, 30.0, 2.6 / 30.0, sample_rounding_policy::nearest, sample_looping_policy::wrap, key0, key1, alpha);

		CHECK(key0 == 2);
		CHECK(key1 == 3);
		CHECK(scalar_near_equal(alpha, 1.0F, error_threshold));
	}

	//////////////////////////////////////////////////////////////////////////

	{
		// Clamping looping policy
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::none, sample_looping_policy::clamp), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::none, sample_looping_policy::clamp), 0.5F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::none, sample_looping_policy::clamp), 0.75F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::none, sample_looping_policy::clamp), 0.5F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::none, sample_looping_policy::clamp), 0.16666667F, error_threshold));

		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::floor, sample_looping_policy::clamp), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::floor, sample_looping_policy::clamp), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::floor, sample_looping_policy::clamp), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::floor, sample_looping_policy::clamp), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::floor, sample_looping_policy::clamp), 0.0F, error_threshold));

		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::ceil, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::ceil, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::ceil, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::ceil, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::ceil, sample_looping_policy::clamp), 1.0F, error_threshold));

		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::nearest, sample_looping_policy::clamp), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::nearest, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::nearest, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::nearest, sample_looping_policy::clamp), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::nearest, sample_looping_policy::clamp), 0.0F, error_threshold));
	}

	{
		// Wrapping looping policy
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::none, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::none, sample_looping_policy::wrap), 0.5F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::none, sample_looping_policy::wrap), 0.75F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::none, sample_looping_policy::wrap), 0.5F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::none, sample_looping_policy::wrap), 0.16666667F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(2.5, 2, 0, sample_rounding_policy::none, sample_looping_policy::wrap), 0.5F, error_threshold));

		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::floor, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::floor, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::floor, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::floor, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::floor, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(2.5, 2, 0, sample_rounding_policy::floor, sample_looping_policy::wrap), 0.0F, error_threshold));

		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::ceil, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::ceil, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::ceil, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::ceil, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::ceil, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(2.5, 2, 0, sample_rounding_policy::ceil, sample_looping_policy::wrap), 1.0F, error_threshold));

		CHECK(scalar_near_equal(find_linear_interpolation_alpha(0.0, 1, 1, sample_rounding_policy::nearest, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 2, sample_rounding_policy::nearest, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 2, sample_rounding_policy::nearest, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 0, 3, sample_rounding_policy::nearest, sample_looping_policy::wrap), 1.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5, 1, 4, sample_rounding_policy::nearest, sample_looping_policy::wrap), 0.0F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(2.5, 2, 0, sample_rounding_policy::nearest, sample_looping_policy::wrap), 1.0F, error_threshold));

		// Deprecated 5-arg float overload forwards to double overload.
		ACL_IMPL_DEPRECATION_WARNING_PUSH
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(1.5F, 1, 2, sample_rounding_policy::none, sample_looping_policy::clamp), 0.5F, error_threshold));
		CHECK(scalar_near_equal(find_linear_interpolation_alpha(2.5F, 2, 0, sample_rounding_policy::nearest, sample_looping_policy::wrap), 1.0F, error_threshold));
		ACL_IMPL_DEPRECATION_WARNING_POP
	}

	//////////////////////////////////////////////////////////////////////////

	CHECK(scalar_near_equal(apply_rounding_policy(0.2F, sample_rounding_policy::none), 0.2F, error_threshold));
	CHECK(apply_rounding_policy(0.2F, sample_rounding_policy::floor) == 0.0F);
	CHECK(apply_rounding_policy(0.2F, sample_rounding_policy::ceil) == 1.0F);
	CHECK(apply_rounding_policy(0.2F, sample_rounding_policy::nearest) == 0.0F);
	CHECK(scalar_near_equal(apply_rounding_policy(0.2F, sample_rounding_policy::per_track), 0.2F, error_threshold));

	CHECK(scalar_near_equal(apply_rounding_policy(0.8F, sample_rounding_policy::none), 0.8F, error_threshold));
	CHECK(apply_rounding_policy(0.8F, sample_rounding_policy::floor) == 0.0F);
	CHECK(apply_rounding_policy(0.8F, sample_rounding_policy::ceil) == 1.0F);
	CHECK(apply_rounding_policy(0.8F, sample_rounding_policy::nearest) == 1.0F);
	CHECK(scalar_near_equal(apply_rounding_policy(0.8F, sample_rounding_policy::per_track), 0.8F, error_threshold));
}

TEST_CASE("interpolation utils exact frame times", "[core][utils]")
{
	const double sample_rates[] =
	{
		24.0,
		25.0,
		30.0,
		60.0,
		120.0,
		24000.0 / 1001.0,
		30000.0 / 1001.0,
		48000.0 / 1001.0,
		60000.0 / 1001.0,
		120000.0 / 1001.0,
		23.976,
		29.97,
	};

	const uint32_t num_samples = 128;
	for (double sample_rate : sample_rates)
	{
		const double clamp_duration = calculate_finite_duration(num_samples, sample_rate);
		const double wrap_duration = calculate_finite_duration(num_samples + 1, sample_rate);
		const double frame_duration = 1.0 / sample_rate;

		for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
		{
			const double times[] =
			{
				double(sample_index) / sample_rate,
				double(sample_index) * frame_duration,
				clamp_duration * (double(sample_index) / double(num_samples - 1)),
			};

			for (double sample_time : times)
			{
				uint32_t key0 = 0;
				uint32_t key1 = 0;
				float alpha = -1.0F;

				find_linear_interpolation_samples_with_sample_rate(num_samples, sample_rate, sample_time, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);
				CHECK(key0 == sample_index);
				CHECK(scalar_near_equal(alpha, 0.0F, 1.0E-12F));

				find_linear_interpolation_samples_with_sample_rate(num_samples, sample_rate, sample_time, sample_rounding_policy::floor, sample_looping_policy::clamp, key0, key1, alpha);
				CHECK(key0 == sample_index);
				CHECK(alpha == 0.0F);

				const double clamped_time = rtm::scalar_min(sample_time, clamp_duration);
				find_linear_interpolation_samples_with_duration(num_samples, clamp_duration, clamped_time, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);
				CHECK(key0 == sample_index);
				CHECK(scalar_near_equal(alpha, 0.0F, 1.0E-12F));

				find_linear_interpolation_samples_with_duration(num_samples, clamp_duration, clamped_time, sample_rounding_policy::floor, sample_looping_policy::clamp, key0, key1, alpha);
				CHECK(key0 == sample_index);
				CHECK(alpha == 0.0F);
			}
		}

		// Clamp at duration must land on the last sample.
		{
			uint32_t key0 = 0;
			uint32_t key1 = 0;
			float alpha = -1.0F;
			find_linear_interpolation_samples_with_sample_rate(num_samples, sample_rate, clamp_duration, sample_rounding_policy::none, sample_looping_policy::clamp, key0, key1, alpha);
			CHECK(key0 == num_samples - 1);
			CHECK(key1 == num_samples - 1);
			CHECK(alpha == 0.0F);

			find_linear_interpolation_samples_with_sample_rate(num_samples, sample_rate, clamp_duration, sample_rounding_policy::floor, sample_looping_policy::clamp, key0, key1, alpha);
			CHECK(key0 == num_samples - 1);
			CHECK(key1 == num_samples - 1);
			CHECK(alpha == 0.0F);
		}

		// Wrap at duration must wrap to sample 0.
		{
			uint32_t key0 = 1;
			uint32_t key1 = 1;
			float alpha = -1.0F;
			find_linear_interpolation_samples_with_sample_rate(num_samples, sample_rate, wrap_duration, sample_rounding_policy::none, sample_looping_policy::wrap, key0, key1, alpha);
			CHECK(key0 == 0);
			CHECK(key1 == 0);
			CHECK(scalar_near_equal(alpha, 0.0F, 1.0E-12F));

			find_linear_interpolation_samples_with_sample_rate(num_samples, sample_rate, wrap_duration, sample_rounding_policy::floor, sample_looping_policy::wrap, key0, key1, alpha);
			CHECK(key0 == 0);
			CHECK(key1 == 0);
			CHECK(alpha == 0.0F);
		}
	}
}

TEST_CASE("sample rate rational encoding", "[core][utils]")
{
	struct test_case_t
	{
		double rate;
		uint32_t expected_num;
		uint16_t expected_den;
	};

	const test_case_t exact_cases[] =
	{
		{ 0.0, 0U, 0U },
		{ 24.0, 24U, 1U },
		{ 30.0, 30U, 1U },
		{ 60.0, 60U, 1U },
		{ 44100.0, 44100U, 1U },
		{ 4294967295.0, 4294967295U, 1U },
		{ 24000.0 / 1001.0, 24000U, 1001U },
		{ 30000.0 / 1001.0, 30000U, 1001U },
		{ 48000.0 / 1001.0, 48000U, 1001U },
		{ 60000.0 / 1001.0, 60000U, 1001U },
		{ 120000.0 / 1001.0, 120000U, 1001U },
		{ 29.97, 2997U, 100U },
		{ 23.976, 2997U, 125U },
		{ 192000.1234, 960000617U, 5000U },
		{ 1.0 / 3.0, 1U, 3U },
		{ 0.5, 1U, 2U },
		{ 1.0 / 65535.0, 1U, 65535U },
	};

	for (const test_case_t& tc : exact_cases)
	{
		acl_impl::tracks_header_v2_t header = {};
		header.version = compressed_tracks_version16::latest;
		header.set_sample_rate(tc.rate);
		CHECK(header.sample_rate_num == tc.expected_num);
		CHECK(header.sample_rate_den == tc.expected_den);
		CHECK(header.get_sample_rate() == tc.rate);
	}

	// Out-of-range rates fall back to IEEE 754 float with den == 0.
	const double fallback_rates[] =
	{
		-0.0,
		-30.0,
		1.0e-6,
		5.0e9,
		std::numeric_limits<double>::denorm_min(),
		std::numeric_limits<double>::infinity(),
		-std::numeric_limits<double>::infinity(),
	};
	for (double rate : fallback_rates)
	{
		acl_impl::tracks_header_v2_t header = {};
		header.version = compressed_tracks_version16::latest;
		header.set_sample_rate(rate);
		CHECK(header.sample_rate_den == 0U);
		CHECK(header.get_sample_rate() == double(float(rate)));
	}

	{
		acl_impl::tracks_header_v2_t header = {};
		header.version = compressed_tracks_version16::latest;
		header.set_sample_rate(std::numeric_limits<double>::quiet_NaN());
		CHECK(header.sample_rate_den == 0U);
		CHECK(std::isnan(header.get_sample_rate()));
	}

	// Boundary and irrational rates remain at least as accurate as float.
	const double approx_rates[] =
	{
		4294967295.5,
		3.14159265358979323846,
		1.41421356237309504880,
	};
	for (double rate : approx_rates)
	{
		acl_impl::tracks_header_v2_t header = {};
		header.version = compressed_tracks_version16::latest;
		header.set_sample_rate(rate);
		const double rational_err = std::abs(header.get_sample_rate() - rate);
		const double float_err = std::abs(double(float(rate)) - rate);
		CHECK(rational_err <= float_err);
	}
}
