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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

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

	track_array_float1f make_scalar_tracks(iallocator& allocator)
	{
		track_array_float1f tracks(allocator, 2);

		for (uint32_t track_index = 0; track_index < 2; ++track_index)
		{
			track_desc_scalarf desc;
			desc.output_index = track_index;
			desc.precision = 0.001F;

			track_float1f track = track_float1f::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
				track[sample_index] = float(sample_index) * (1.0F + float(track_index));

			tracks[track_index] = std::move(track);
		}

		return tracks;
	}

	enum class cancellation_trigger
	{
		none,
		first_allocation,
		bit_rate_database_allocation,
	};

	// An allocator that sets a cancellation flag when compression reaches a chosen allocation.
	// The first allocation happens after the initial cancellation check, so setting the flag there
	// deterministically cancels at the following check. The bit rate database allocation happens
	// when quantization starts, after the preparation checks, so setting the flag there
	// deterministically cancels during quantization.
	class cancelling_allocator final : public iallocator
	{
	public:
		void arm(std::atomic<bool>* flag, cancellation_trigger trigger)
		{
			m_flag = flag;
			m_trigger = trigger;
			m_num_allocations = 0;
		}

		void disarm() { m_flag = nullptr; }

		virtual void* allocate(size_t size, size_t alignment = k_default_alignment) override
		{
			if (m_flag != nullptr)
			{
				++m_num_allocations;

				// The bit rate database made by quantization is the first large allocation
				// with a 64-byte alignment, earlier stages only make smaller ones.
				const bool is_bit_rate_database_allocation = alignment == 64 && size >= 8192;
				if ((m_trigger == cancellation_trigger::first_allocation && m_num_allocations == 1) ||
					(m_trigger == cancellation_trigger::bit_rate_database_allocation && is_bit_rate_database_allocation))
					m_flag->store(true);
			}

			return m_allocator.allocate(size, alignment);
		}

		virtual void deallocate(void* ptr, size_t size) override
		{
			if (ptr != nullptr)
				m_allocator.deallocate(ptr, size);
		}

	private:
		ansi_allocator m_allocator;
		std::atomic<bool>* m_flag = nullptr;
		cancellation_trigger m_trigger = cancellation_trigger::none;
		uint32_t m_num_allocations = 0;
	};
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
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") == 0);
		REQUIRE(compressed == nullptr);
	}

	// Invalid settings are reported before the cancellation flag is checked
	{
		std::atomic<bool> cancelled;
		cancelled.store(true);

		compression_settings settings = get_default_compression_settings();
		settings.cancellation_flag = &cancelled;
		settings.keyframe_stripping.proportion = 2.0F;

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);

		REQUIRE(result.any());
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") != 0);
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

TEST_CASE("compression cancellation flag set after starting", "[compression][cancellation]")
{
	ansi_allocator tracks_allocator;
	track_array_vqvf tracks = make_tracks(tracks_allocator);

	cancelling_allocator allocator;
	compression_settings settings = get_default_compression_settings();

	// Setting the flag on the first allocation happens after the initial check and
	// deterministically cancels at the check after the streams are prepared.
	// The allocator asserts at its destruction that the cancelled compression freed
	// every allocation it made.
	{
		std::atomic<bool> cancelled;
		cancelled.store(false);

		settings.cancellation_flag = &cancelled;
		allocator.arm(&cancelled, cancellation_trigger::first_allocation);

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);
		allocator.disarm();

		REQUIRE(cancelled.load());
		REQUIRE(result.any());
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") == 0);
		REQUIRE(compressed == nullptr);
	}

	// Setting the flag when quantization starts happens after the preparation checks and
	// deterministically cancels during the bit rate search in quantization.
	{
		std::atomic<bool> cancelled;
		cancelled.store(false);

		settings.cancellation_flag = &cancelled;
		allocator.arm(&cancelled, cancellation_trigger::bit_rate_database_allocation);

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);
		allocator.disarm();

		REQUIRE(cancelled.load());
		REQUIRE(result.any());
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") == 0);
		REQUIRE(compressed == nullptr);
	}
}

TEST_CASE("scalar compression cancellation flag aborts compression", "[compression][cancellation]")
{
	ansi_allocator tracks_allocator;
	track_array_float1f tracks = make_scalar_tracks(tracks_allocator);

	cancelling_allocator allocator;
	compression_settings settings = get_default_compression_settings();

	// With the cancellation flag already set, compression is aborted immediately
	{
		std::atomic<bool> cancelled;
		cancelled.store(true);

		settings.cancellation_flag = &cancelled;

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);

		REQUIRE(result.any());
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") == 0);
		REQUIRE(compressed == nullptr);
	}

	// Setting the flag on the first allocation happens after the initial check and
	// deterministically cancels at the check after the tracks are prepared.
	{
		std::atomic<bool> cancelled;
		cancelled.store(false);

		settings.cancellation_flag = &cancelled;
		allocator.arm(&cancelled, cancellation_trigger::first_allocation);

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);
		allocator.disarm();

		REQUIRE(cancelled.load());
		REQUIRE(result.any());
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") == 0);
		REQUIRE(compressed == nullptr);
	}

	// Invalid settings are reported before the cancellation flag is checked,
	// like on the transform path.
	{
		std::atomic<bool> cancelled;
		cancelled.store(true);

		settings.cancellation_flag = &cancelled;
		settings.keyframe_stripping.proportion = 2.0F;

		compressed_tracks* compressed = nullptr;
		error_result result;
		compress(allocator, tracks, settings, compressed, result);

		REQUIRE(result.any());
		REQUIRE(std::strcmp(result.c_str(), "Compression was cancelled") != 0);
		REQUIRE(compressed == nullptr);
	}
}
