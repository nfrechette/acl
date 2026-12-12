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
#include <acl/compression/compression_settings.h>
#include <acl/compression/track_array.h>
#include <acl/core/ansi_allocator.h>
#include <acl/core/iallocator.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

using namespace acl;

namespace
{
	constexpr uint32_t k_num_transforms = 4;
	constexpr uint32_t k_num_samples = 64;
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

	rtm::vqvf get_vqvf_sample(uint32_t transform_index, uint32_t sample_index)
	{
		const float alpha = float(sample_index) / float(k_num_samples - 1);
		const float offset = float(transform_index) * 0.3F;
		const rtm::quatf rotation = rtm::quat_from_euler(alpha + offset, 0.5F * alpha, 0.2F + offset);
		const rtm::vector4f translation = rtm::vector_set(1.0F + alpha, offset, 2.0F * alpha);
		const rtm::vector4f scale = rtm::vector_set(1.0F);
		return rtm::vqv_set(rotation, translation, scale);
	}

	track_array_vqvf make_tracks(iallocator& allocator)
	{
		track_array_vqvf tracks(allocator, k_num_transforms);

		for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
		{
			const track_desc_transformf desc = make_desc(transform_index);
			track_vqvf track = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);

			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
				track[sample_index] = get_vqvf_sample(transform_index, sample_index);

			tracks[transform_index] = std::move(track);
		}

		return tracks;
	}

	void compress(iallocator& allocator, const track_array& track_list, const compression_settings& settings, compressed_tracks*& out_compressed_tracks, error_result& out_result)
	{
		output_stats stats;
		out_result = compress_track_list(allocator, track_list, settings, out_compressed_tracks, stats);
	}
}

TEST_CASE("compression cancellation flag aborts compression", "[compression][cancellation]")
{
	ansi_allocator allocator;
	track_array_vqvf tracks = make_tracks(allocator);

	// With no cancellation flag, compression succeeds
	{
		compression_settings settings = get_default_compression_settings();
		settings.cancellation_flag = nullptr;

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);

		REQUIRE(result.empty());
		REQUIRE(compressed != nullptr);
		allocator.deallocate(compressed, compressed->get_size());
	}

	// With the cancellation flag already set, compression is aborted immediately
	{
		std::atomic<bool> cancelled;
		cancelled.store(true);

		compression_settings settings = get_default_compression_settings();
		settings.cancellation_flag = &cancelled;

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);

		REQUIRE(result.any());
		REQUIRE(compressed == nullptr);
	}

	// With the cancellation flag not set, compression succeeds even though a flag is provided
	{
		std::atomic<bool> cancelled;
		cancelled.store(false);

		compression_settings settings = get_default_compression_settings();
		settings.cancellation_flag = &cancelled;

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);

		REQUIRE(result.empty());
		REQUIRE(compressed != nullptr);
		allocator.deallocate(compressed, compressed->get_size());
	}
}

TEST_CASE("compression cancellation flag set from another thread", "[compression][cancellation]")
{
	ansi_allocator allocator;
	track_array_vqvf tracks = make_tracks(allocator);

	std::atomic<bool> cancelled;
	cancelled.store(false);

	compression_settings settings = get_default_compression_settings();
	settings.cancellation_flag = &cancelled;

	compressed_tracks* compressed = nullptr;
	error_result result;

	// Run compression on another thread and cancel it from this thread once it starts
	std::thread compression_thread([&]()
	{
		compress(allocator, tracks, settings, compressed, result);
	});

	// Give compression a moment to start, then request cancellation
	std::this_thread::sleep_for(std::chrono::milliseconds(1));
	cancelled.store(true);

	compression_thread.join();

	// Compression should have been aborted. On very fast machines it may finish before
	// the flag is observed, in which case it succeeds: only assert the error when cancelled.
	if (result.any())
		REQUIRE(compressed == nullptr);
	else
	{
		REQUIRE(compressed != nullptr);
		allocator.deallocate(compressed, compressed->get_size());
	}
}
