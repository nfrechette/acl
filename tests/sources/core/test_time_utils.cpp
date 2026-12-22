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

#include <acl/core/time_utils.h>
#include <rtm/scalard.h>

#include <limits>

using namespace acl;
using namespace rtm;

TEST_CASE("misc utils", "[core][utils]")
{
	CHECK(calculate_num_samples(0.0, 30.0) == 0);
	CHECK(calculate_num_samples(1.0, 30.0) == 31);
	CHECK(calculate_num_samples(1.0, 24.0) == 25);
	CHECK(calculate_num_samples(1.0 / 30.0, 30.0) == 2);
	CHECK(calculate_num_samples(std::numeric_limits<double>::infinity(), 30.0) == 1);

	CHECK(calculate_duration(0, 30.0) == 0.0);
	CHECK(calculate_duration(1, 30.0) == std::numeric_limits<double>::infinity());
	CHECK(calculate_duration(1, 8.0) == std::numeric_limits<double>::infinity());
	CHECK(scalar_near_equal(calculate_duration(31, 30.0), 1.0, 1.0E-12));
	CHECK(scalar_near_equal(calculate_duration(9, 8.0), 1.0, 1.0E-12));

	CHECK(calculate_finite_duration(0, 30.0) == 0.0);
	CHECK(calculate_finite_duration(1, 30.0) == 0.0);
	CHECK(calculate_finite_duration(1, 8.0) == 0.0);
	CHECK(scalar_near_equal(calculate_finite_duration(31, 30.0), 1.0, 1.0E-12));
	CHECK(scalar_near_equal(calculate_finite_duration(9, 8.0), 1.0, 1.0E-12));
}
