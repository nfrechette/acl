////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2022 Nicholas Frechette & Animation Compression Library contributors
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

#include <acl/compression/impl/segment.transform.h>
#include <acl/core/ansi_allocator.h>

#include <vector>

TEST_CASE("Segment splitting", "[compression][impl]")
{
	acl::ansi_allocator allocator;

	acl::acl_impl::compression_segmenting_settings settings;
	settings.ideal_num_samples = 16;
	settings.max_num_samples = 31;

	// Test cases where no segment split occurs
	uint32_t num_estimated_segments = 0;
	uint32_t num_segments = 0;
	uint32_t* num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 0, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 0);
	CHECK(num_segments == 0);
	CHECK(num_samples_per_segment == nullptr);

	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 31, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 0);
	CHECK(num_segments == 0);
	CHECK(num_samples_per_segment == nullptr);

	// Max is exceeded, we have 2 segments
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 32, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 2);
	CHECK(num_segments == 2);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 16);
	CHECK(num_samples_per_segment[1] == 16);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);

	// 35 samples stays at 2 segments: [18, 17]
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 35, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 2);
	CHECK(num_segments == 2);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 18);
	CHECK(num_samples_per_segment[1] == 17);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);

	// 39 samples is the largest count that stays at 2 segments: [20, 19]
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 39, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 2);
	CHECK(num_segments == 2);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 20);
	CHECK(num_samples_per_segment[1] == 19);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);

	// 40 samples rounds up to 3 balanced segments: [14, 13, 13]
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 40, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 3);
	CHECK(num_segments == 3);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 14);
	CHECK(num_samples_per_segment[1] == 13);
	CHECK(num_samples_per_segment[2] == 13);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);

	// 47 samples uses 3 balanced segments: [16, 16, 15]
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 47, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 3);
	CHECK(num_segments == 3);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 16);
	CHECK(num_samples_per_segment[1] == 16);
	CHECK(num_samples_per_segment[2] == 15);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);

	// 48 samples is an exact multiple of 16: 3 segments of 16 samples
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 48, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 3);
	CHECK(num_segments == 3);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 16);
	CHECK(num_samples_per_segment[1] == 16);
	CHECK(num_samples_per_segment[2] == 16);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);

	// 64 samples is an exact multiple of 16: 4 segments of 16 samples
	num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, 64, settings, num_estimated_segments, num_segments);

	CHECK(num_estimated_segments == 4);
	CHECK(num_segments == 4);
	REQUIRE(num_samples_per_segment != nullptr);
	CHECK(num_samples_per_segment[0] == 16);
	CHECK(num_samples_per_segment[1] == 16);
	CHECK(num_samples_per_segment[2] == 16);
	CHECK(num_samples_per_segment[3] == 16);
	acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);
}

TEST_CASE("Segment splitting decompression lookup invariant", "[compression][impl]")
{
	acl::ansi_allocator allocator;

	const uint32_t ideal_values[] = { 8U, 10U, 12U, 16U, 20U, 24U, 31U };
	const uint32_t max_num_samples = 31U;

	std::vector<uint32_t> segment_start_indices;

	for (uint32_t ideal_num_samples : ideal_values)
	{
		acl::acl_impl::compression_segmenting_settings settings;
		settings.ideal_num_samples = ideal_num_samples;
		settings.max_num_samples = max_num_samples;

		for (uint32_t num_samples = max_num_samples + 1U; num_samples <= 2048U; ++num_samples)
		{
			uint32_t num_estimated_segments = 0;
			uint32_t num_segments = 0;
			uint32_t* num_samples_per_segment = acl::acl_impl::split_samples_per_segment(allocator, num_samples, settings, num_estimated_segments, num_segments);

			REQUIRE(num_samples_per_segment != nullptr);
			REQUIRE(num_segments >= 2U);
			REQUIRE(num_estimated_segments == num_segments);

			segment_start_indices.resize(size_t(num_segments) + 1U);
			uint32_t total_samples = 0;
			for (uint32_t segment_index = 0; segment_index < num_segments; ++segment_index)
			{
				const uint32_t count = num_samples_per_segment[segment_index];
				REQUIRE(count >= 1U);
				REQUIRE(count <= max_num_samples);
				if (segment_index > 0U)
					REQUIRE(count <= num_samples_per_segment[segment_index - 1U]);

				segment_start_indices[segment_index] = total_samples;
				total_samples += count;
			}
			segment_start_indices[num_segments] = 0xFFFFFFFFU;
			REQUIRE(total_samples == num_samples);
			REQUIRE((num_samples_per_segment[0] - num_samples_per_segment[num_segments - 1U]) <= 1U);

			// Simulate the exact segment lookup loop from decompression.transform.h
			const uint32_t approx_num_samples_per_segment = num_samples / num_segments;
			REQUIRE(approx_num_samples_per_segment > 0U);

			uint32_t expected_segment = 0;
			for (uint32_t key_frame0 = 0; key_frame0 < num_samples; ++key_frame0)
			{
				while (key_frame0 >= segment_start_indices[expected_segment + 1U])
					expected_segment++;

				const uint32_t approx_segment_index = key_frame0 / approx_num_samples_per_segment;
				const uint32_t start_segment_index = approx_segment_index > 0U ? (approx_segment_index - 1U) : 0U;
				const uint32_t end_segment_index = start_segment_index + 4U;

				bool found = false;
				uint32_t found_segment0 = 0;
				for (uint32_t segment_index = start_segment_index; segment_index < end_segment_index; ++segment_index)
				{
					REQUIRE(segment_index <= num_segments);
					if (key_frame0 < segment_start_indices[segment_index])
					{
						REQUIRE(segment_index > 0U);
						found_segment0 = segment_index - 1U;
						found = true;
						break;
					}
				}

				REQUIRE(found);
				REQUIRE(found_segment0 == expected_segment);
			}

			acl::deallocate_type_array(allocator, num_samples_per_segment, num_estimated_segments);
		}
	}
}
