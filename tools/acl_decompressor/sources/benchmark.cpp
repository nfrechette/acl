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

#include "benchmark.h"

#include <acl/core/ansi_allocator.h>
#include <acl/core/compressed_tracks.h>
#include <acl/core/memory_utils.h>
#include <acl/core/impl/bit_cast.impl.h>
#include <acl/compression/compress.h>
#include <acl/compression/convert.h>
#include "acl/compression/pre_process.h"

#include <benchmark/benchmark.h>

#include <rtm/scalard.h>

#include <sjson/parser.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <pthread.h>
#elif defined(__linux__)
#include <sched.h>
#include <cstdio>
#endif

//////////////////////////////////////////////////////////////////////////
// Constants

static constexpr uint32_t k_cpu_cache_size = 8 * 1024 * 1024;	// Assume a 8 MB cache which is common for L3 modules (iPad, Zen2)

// In practice, CPUs do not always evict the least recently used cache line.
// To ensure every cache line is evicted, we allocate our buffer 4x larger than the CPU cache.
// We use a custom memset function to make sure that streaming writes aren't used which would
// bypass the CPU cache and not evict anything.
static constexpr uint32_t k_flush_buffer_size = k_cpu_cache_size * 4;

// On a modern desktop, 4KB pages are used and the VMEM Level 1 translation has 512 entries each spanning 1 GB.
// We'll assume that in the real world there is a reasonable chance that memory touched will live within
// the same 1 GB region and thus be in some level of the CPU cache.

// The VMEM Level 2 translation has 512 entries each spanning 2 MB.
// This means the cache line we load to find a page offset contains a span of 16 MB within it (a cache
// line contains 8 entries of 8 bytes each).
// To ensure we don't touch cache lines that belong to our input buffer as we flush the CPU cache,
// we add sufficient padding at both ends of the flush buffer. Since we'll access it linearly,
// the hardware prefetcher might pull in cache lines ahead. We assume it won't pull more than 4 cache
// lines ahead. We also want to avoid the VMEM table entries being touched and so we pad by 16 MB on either side.
static constexpr uint32_t k_vmem_padding = 16 * 1024 * 1024;
static constexpr uint32_t k_padded_flush_buffer_size = k_vmem_padding + k_flush_buffer_size + k_vmem_padding;

#if defined(ACL_IMPL_BENCHMARK_ENABLE_BTB_FLUSH)
	// When we flush the BTB cache to measure branch performance sensitive code, we cannot run multiple copies
	// because each one would need its own copy of the code (e.g. multiple versions of identical code with unique
	// branch targets). This is impractical and it would mean that we would have to prevent the linker from merging
	// identical symbols/functions which other parts of the code might rely on for performance.
	// As such, we have no choice but to flush in between each measurement.
	// We keep two copies: one to warm up the code cache, and the other to measure with a cold cache
	static constexpr uint32_t k_num_copies = 2;
#else
	// We allocate 220 copies of the compressed clip and align them to reduce the flush cost
	// by flushing only when we loop around. We pad each copy to 16 MB to ensure no VMEM entry sharing in level 2.
	// A compressed clip that takes 60 MB would end up using round_up_to_multiple_of(60 MB, 16 MB) * 220 = 13.75 GB
	static constexpr uint32_t k_num_copies = 220;
#endif

// Align our clip copy buffer to a 2 MB boundary to reduce VMEM noise
static constexpr uint32_t k_clip_buffer_alignment = 2 * 1024 * 1024;

//////////////////////////////////////////////////////////////////////////

enum class PlaybackDirection
{
	Forward,
	Backward,
	Random,
};

enum class DecompressionFunction
{
	DecompressPose,
	DecompressBone,
	Memcpy,
};

enum class CPUCacheTemperature
{
	// A single clip is used and decompression runs in a tight loop
	Warm,

	// Two clips are used, one to prime the code cache, the other to measure
	Cold,
};

struct benchmark_transform_decompression_settings final : public acl::default_transform_decompression_settings
{
	// Only support our latest version
	static constexpr acl::compressed_tracks_version16 version_supported() { return acl::compressed_tracks_version16::latest; }

	// No need for safety checks
	static constexpr bool skip_initialize_safety_checks() { return true; }
};

struct benchmark_state
{
	acl::compressed_tracks* compressed_tracks = nullptr;	// Original clip

	acl::compressed_tracks** decompression_instances = nullptr;
	acl::decompression_context<benchmark_transform_decompression_settings>* decompression_contexts = nullptr;
	uint8_t* clip_copy_buffer = nullptr;
	uint8_t* flush_buffer = nullptr;

	uint32_t pose_size = 0;
	uint32_t clip_copy_buffer_size = 0;

	// The clips that prepare_clip registers, in the order of the metadata file.
	// The cold benchmark decompresses some of them before each measurement, see decompress_other_clips.
	std::vector<acl::compressed_tracks*> all_clips;
	acl::decompression_context<benchmark_transform_decompression_settings>* other_clip_contexts = nullptr;
	uint32_t num_other_clip_contexts = 0;
	uint32_t other_clip_max_num_tracks = 1;
};

acl::ansi_allocator s_allocator;
static benchmark_state s_benchmark_state;

// The number of other clips that the cold benchmark decompresses before each measurement, see benchmark.h
static constexpr uint32_t k_num_other_clips = ACL_IMPL_BENCHMARK_NUM_OTHER_CLIPS;

static void setup_other_clips()
{
	if (k_num_other_clips == 0 || s_benchmark_state.other_clip_contexts != nullptr)
		return;	// Not used or already initialized

	s_benchmark_state.num_other_clip_contexts = uint32_t(s_benchmark_state.all_clips.size());
	s_benchmark_state.other_clip_contexts = acl::allocate_type_array<acl::decompression_context<benchmark_transform_decompression_settings>>(s_allocator, s_benchmark_state.num_other_clip_contexts);

	for (uint32_t clip_index = 0; clip_index < s_benchmark_state.num_other_clip_contexts; ++clip_index)
	{
		const bool is_initialized = s_benchmark_state.other_clip_contexts[clip_index].initialize(*s_benchmark_state.all_clips[clip_index]);
		ACL_ASSERT(is_initialized, "Failed to initialize the decompression context"); (void)is_initialized;

		s_benchmark_state.other_clip_max_num_tracks = std::max<uint32_t>(s_benchmark_state.other_clip_max_num_tracks, s_benchmark_state.all_clips[clip_index]->get_num_tracks());
	}

	printf("Other clips: %u before each cold measurement, from a set of %u clips\n", k_num_other_clips, s_benchmark_state.num_other_clip_contexts);
}

// In a game, the decompression of a clip usually follows the decompression of a different clip.
// To get the same branch predictor state, we decompress other clips before each measurement.
// We do not measure them. Each benchmark run starts with the same clip and the same sample times,
// thus each build does the same work. The clip that we measure is not in the sequence.
static void decompress_other_clips(const acl::compressed_tracks& measured_tracks, DecompressionFunction decompression_function,
	acl::acl_impl::debug_track_writer& pose_writer, uint32_t& clip_index, std::default_random_engine& random_engine)
{
	const uint32_t num_other_clip_contexts = s_benchmark_state.num_other_clip_contexts;
	if (k_num_other_clips == 0 || num_other_clip_contexts < 2)
		return;

	std::uniform_real_distribution<double> sample_time_distribution(0.0, 1.0);

	for (uint32_t other_index = 0; other_index != k_num_other_clips; ++other_index)
	{
		if (s_benchmark_state.all_clips[clip_index % num_other_clip_contexts] == &measured_tracks)
			clip_index++;

		const uint32_t context_index = clip_index % num_other_clip_contexts;
		clip_index++;

		const acl::compressed_tracks& other_tracks = *s_benchmark_state.all_clips[context_index];
		acl::decompression_context<benchmark_transform_decompression_settings>& context = s_benchmark_state.other_clip_contexts[context_index];

		const double duration = other_tracks.get_finite_duration(acl::sample_looping_policy::non_looping);
		context.seek(sample_time_distribution(random_engine) * duration, acl::sample_rounding_policy::none);

		switch (decompression_function)
		{
		case DecompressionFunction::DecompressPose:
			context.decompress_tracks(pose_writer);
			break;
		case DecompressionFunction::DecompressBone:
		{
			const uint32_t num_tracks = other_tracks.get_num_tracks();
			for (uint32_t bone_index = 0; bone_index < num_tracks; ++bone_index)
				context.decompress_track(bone_index, pose_writer);
			break;
		}
		case DecompressionFunction::Memcpy:
			break;
		}
	}
}

bool request_performance_core()
{
#if defined(__APPLE__)
	// macOS and iOS have no API to pin a thread to a core, and arm64 does not support THREAD_AFFINITY_POLICY.
	// The scheduler uses the QoS class of a thread to select a core type. With the user interactive class,
	// the scheduler puts the thread on a performance core. It can move the thread to an efficiency core
	// only when all the performance cores are busy.
	return pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
#elif defined(__linux__)
	// Linux and Android can pin a thread to a core. A phone has cores with different speeds,
	// and its fastest core does not have a fixed index. We pin the thread to the allowed core with
	// the highest maximum frequency. When two cores have the same frequency, we use the core
	// with the higher index because the OS often handles interrupts on core 0.
	cpu_set_t allowed_cores;
	CPU_ZERO(&allowed_cores);
	if (sched_getaffinity(0, sizeof(allowed_cores), &allowed_cores) != 0)
		return false;

	int selected_core = -1;
	long selected_max_frequency_khz = -1;
	for (int core_index = 0; core_index < CPU_SETSIZE; ++core_index)
	{
		if (!CPU_ISSET(core_index, &allowed_cores))
			continue;

		// When the OS does not give the frequency, all the cores have the same value and we use the last allowed core
		long max_frequency_khz = 0;

		char frequency_filename[128];
		std::snprintf(frequency_filename, sizeof(frequency_filename), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", core_index);

		std::FILE* frequency_file = std::fopen(frequency_filename, "r");
		if (frequency_file != nullptr)
		{
			if (std::fscanf(frequency_file, "%ld", &max_frequency_khz) != 1)
				max_frequency_khz = 0;
			std::fclose(frequency_file);
		}

		if (max_frequency_khz >= selected_max_frequency_khz)
		{
			selected_core = core_index;
			selected_max_frequency_khz = max_frequency_khz;
		}
	}

	if (selected_core < 0)
		return false;

	cpu_set_t selected_cores;
	CPU_ZERO(&selected_cores);
	CPU_SET(selected_core, &selected_cores);
	if (sched_setaffinity(0, sizeof(selected_cores), &selected_cores) != 0)
		return false;

	std::printf("The benchmark runs on core %d (maximum frequency: %ld kHz)\n", selected_core, selected_max_frequency_khz);
	return true;
#else
	return true;
#endif
}

void clear_benchmark_state()
{
	acl::deallocate_type_array(s_allocator, s_benchmark_state.decompression_contexts, k_num_copies);
	acl::deallocate_type_array(s_allocator, s_benchmark_state.decompression_instances, k_num_copies);
	acl::deallocate_type_array(s_allocator, s_benchmark_state.clip_copy_buffer, s_benchmark_state.clip_copy_buffer_size);
	acl::deallocate_type_array(s_allocator, s_benchmark_state.flush_buffer, k_padded_flush_buffer_size);
	acl::deallocate_type_array(s_allocator, s_benchmark_state.other_clip_contexts, s_benchmark_state.num_other_clip_contexts);

	s_benchmark_state = benchmark_state();
}

static void allocate_static_buffers()
{
	if (s_benchmark_state.flush_buffer != nullptr)
		return;	// Already allocated

	s_benchmark_state.decompression_instances = acl::allocate_type_array<acl::compressed_tracks*>(s_allocator, k_num_copies);
	s_benchmark_state.decompression_contexts = acl::allocate_type_array<acl::decompression_context<benchmark_transform_decompression_settings>>(s_allocator, k_num_copies);
	s_benchmark_state.flush_buffer = acl::allocate_type_array<uint8_t>(s_allocator, k_padded_flush_buffer_size);
}

static void setup_benchmark_state(acl::compressed_tracks& compressed_tracks)
{
	allocate_static_buffers();
	setup_other_clips();

	const uint32_t num_tracks = compressed_tracks.get_num_tracks();
	const uint32_t compressed_size = compressed_tracks.get_size();

	const uint32_t num_bytes_per_track = (4 + 3 + 3) * sizeof(float);	// Rotation, Translation, Scale
	const uint32_t pose_size = num_tracks * num_bytes_per_track;

	// Each clip is rounded up to a multiple of our VMEM padding
	const uint32_t padded_clip_size = acl::align_to(compressed_size, k_vmem_padding);
	const uint32_t clip_buffer_size = padded_clip_size * k_num_copies;

	acl::compressed_tracks** decompression_instances = s_benchmark_state.decompression_instances;
	acl::decompression_context<benchmark_transform_decompression_settings>* decompression_contexts = s_benchmark_state.decompression_contexts;
	uint8_t* clip_copy_buffer = s_benchmark_state.clip_copy_buffer;

	if (clip_buffer_size > s_benchmark_state.clip_copy_buffer_size)
	{
		// Allocate our new clip copy buffer
		clip_copy_buffer = acl::allocate_type_array_aligned<uint8_t>(s_allocator, clip_buffer_size, k_clip_buffer_alignment);

		s_benchmark_state.clip_copy_buffer = clip_copy_buffer;
		s_benchmark_state.clip_copy_buffer_size = clip_buffer_size;
	}

	printf("Pose size: %u bytes, clip size: %.2f MB\n", pose_size, double(compressed_size) / (1024.0 * 1024.0));

	// Create our copies
	for (uint32_t copy_index = 0; copy_index < k_num_copies; ++copy_index)
	{
		uint8_t* buffer = clip_copy_buffer + (copy_index * padded_clip_size);
		std::memcpy(buffer, &compressed_tracks, compressed_size);

		decompression_instances[copy_index] = acl::acl_impl::bit_cast<acl::compressed_tracks*>(buffer);
	}

	// Create our decompression contexts
	for (uint32_t instance_index = 0; instance_index < k_num_copies; ++instance_index)
	{
		const bool is_initialized = decompression_contexts[instance_index].initialize(*decompression_instances[instance_index]);
		ACL_ASSERT(is_initialized, "Failed to initialize the decompression context"); (void)is_initialized;
	}

	s_benchmark_state.compressed_tracks = &compressed_tracks;
	s_benchmark_state.pose_size = pose_size;
}

static void memset_impl(uint8_t* buffer, size_t buffer_size, uint8_t value)
{
	for (uint8_t* ptr = buffer; ptr < buffer + buffer_size; ++ptr)
		*ptr = value;
}

#if defined(ACL_IMPL_BENCHMARK_ENABLE_BTB_FLUSH)
#define JUMP_X1 \
	{ \
		uint32_t test_count = num_loops; \
		do \
		{ \
			/* Volatile store to prevent stripping */ \
			counter = test_count--; \
		} \
		while (test_count != 0); \
	}

#define JUMP_X8 \
	JUMP_X1 \
	JUMP_X1 \
	JUMP_X1 \
	JUMP_X1 \
	JUMP_X1 \
	JUMP_X1 \
	JUMP_X1 \
	JUMP_X1

#define JUMP_X64 \
	JUMP_X8 \
	JUMP_X8 \
	JUMP_X8 \
	JUMP_X8 \
	JUMP_X8 \
	JUMP_X8 \
	JUMP_X8 \
	JUMP_X8

#define JUMP_X512 \
	JUMP_X64 \
	JUMP_X64 \
	JUMP_X64 \
	JUMP_X64 \
	JUMP_X64 \
	JUMP_X64 \
	JUMP_X64 \
	JUMP_X64

static RTM_FORCE_NOINLINE uint32_t execute_jumps(uint32_t num_loops)
{
	// Dummy counter to prevent the compiler from stripping out dummy jumps
	volatile uint32_t counter = 0;

	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512

#if 0
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
	JUMP_X512
#endif

	return counter;
}
#endif	// defined(ACL_IMPL_BENCHMARK_ENABLE_BTB_FLUSH)

static RTM_FORCE_NOINLINE uint32_t flush_branch_prediction()
{
	// Dummy counter to prevent the compiler from stripping out dummy jumps
	volatile uint32_t counter = 0;

#if defined(ACL_IMPL_BENCHMARK_ENABLE_BTB_FLUSH)
	uint32_t num_loops = 3;
	do
	{
		counter = execute_jumps(num_loops);
		num_loops--;
	}
	while (num_loops != 0);
#endif

	return counter;
}

void benchmark_decompression(benchmark::State& state)
{
	acl::compressed_tracks& compressed_tracks = *acl::acl_impl::bit_cast<acl::compressed_tracks*>(state.range(0));
	const PlaybackDirection playback_direction = static_cast<PlaybackDirection>(state.range(1));
	const DecompressionFunction decompression_function = static_cast<DecompressionFunction>(state.range(2));
	const CPUCacheTemperature cpu_cache_temperature = static_cast<CPUCacheTemperature>(state.range(3));

	if (s_benchmark_state.compressed_tracks != &compressed_tracks)
		setup_benchmark_state(compressed_tracks);	// We have a new clip, setup everything

	// Use clamp policy as it is the most common
	const double duration = compressed_tracks.get_finite_duration(acl::sample_looping_policy::non_looping);

	constexpr uint32_t k_num_decompression_samples = 100;
	double sample_times[k_num_decompression_samples];
	for (uint32_t sample_index = 0; sample_index < k_num_decompression_samples; ++sample_index)
	{
		const double normalized_sample_time = double(sample_index) / double(k_num_decompression_samples - 1);
		sample_times[sample_index] = rtm::scalar_clamp(normalized_sample_time, 0.0, 1.0) * duration;
	}

	switch (playback_direction)
	{
	case PlaybackDirection::Forward:
	default:
		break;
	case PlaybackDirection::Backward:
		std::reverse(&sample_times[0], &sample_times[k_num_decompression_samples]);
		break;
	case PlaybackDirection::Random:
		std::shuffle(&sample_times[0], &sample_times[k_num_decompression_samples], std::default_random_engine(0));
		break;
	}

	acl::compressed_tracks** decompression_instances = s_benchmark_state.decompression_instances;
	acl::decompression_context<benchmark_transform_decompression_settings>* decompression_contexts = s_benchmark_state.decompression_contexts;
	uint8_t* flush_buffer = s_benchmark_state.flush_buffer;
	const uint32_t pose_size = s_benchmark_state.pose_size;

	const uint32_t num_tracks = compressed_tracks.get_num_tracks();
	acl::acl_impl::debug_track_writer pose_writer(s_allocator, acl::track_type8::vqvf, num_tracks);

	uint32_t current_context_index = 0;
	uint32_t current_sample_index = 0;
	uint8_t flush_value = 2;

	// Each benchmark run decompresses the same sequence of other clips, see decompress_other_clips
	acl::acl_impl::debug_track_writer other_pose_writer(s_allocator, acl::track_type8::vqvf, s_benchmark_state.other_clip_max_num_tracks);
	uint32_t other_clip_index = 0;
	std::default_random_engine other_clip_random_engine(1);

	if (cpu_cache_temperature == CPUCacheTemperature::Cold)
	{

		// Flush the CPU code & data caches
		memset_impl(flush_buffer + k_vmem_padding, k_flush_buffer_size, 1);

		// Warm up the code cache and output pose
		// It is rare to decompress a single clip in a short space of time
		// Typically, multiple clips are decompressed and blended together
		// and so while it is common for the decompressed data to be cold
		// each clip, the code typically lives in L2
		// Similarly, the output pose is likely warm on the CPU L1 or L2
		// Output poses are often re-used and recycled since they have the
		// same size for multiple clips blended together. Even when that
		// isn't the case, the bind pose is often pre-filled in it just
		// before decompression. Either way, the output pose is generally
		// warm in the CPU cache.
		{
			// We use the first context to warm things up
			acl::decompression_context<benchmark_transform_decompression_settings>& context = decompression_contexts[0];
			context.seek(0.0, acl::sample_rounding_policy::none);

			switch (decompression_function)
			{
			case DecompressionFunction::DecompressPose:
				context.decompress_tracks(pose_writer);
				break;
			case DecompressionFunction::DecompressBone:
				context.decompress_track(0, pose_writer);
				break;
			case DecompressionFunction::Memcpy:
				std::memcpy(pose_writer.get_vqvf_tracks(), decompression_instances[0], pose_size);
				break;
			}

			current_context_index++;
		}

		// Flush the CPU BTB cache
		flush_branch_prediction();
	}

	for (auto _ : state)
	{
		(void)_;

		if (cpu_cache_temperature == CPUCacheTemperature::Cold)
			decompress_other_clips(compressed_tracks, decompression_function, other_pose_writer, other_clip_index, other_clip_random_engine);

		const auto start = std::chrono::high_resolution_clock::now();

		const double sample_time = sample_times[current_sample_index];

		{
			acl::decompression_context<benchmark_transform_decompression_settings>& context = decompression_contexts[current_context_index];

			// Interpolate as this is the most common scenario
			context.seek(sample_time, acl::sample_rounding_policy::none);

			switch (decompression_function)
			{
			case DecompressionFunction::DecompressPose:
				context.decompress_tracks(pose_writer);
				break;
			case DecompressionFunction::DecompressBone:
				for (uint32_t bone_index = 0; bone_index < num_tracks; ++bone_index)
					context.decompress_track(bone_index, pose_writer);
				break;
			case DecompressionFunction::Memcpy:
				std::memcpy(pose_writer.get_vqvf_tracks(), decompression_instances[current_context_index], pose_size);
				break;
			}
		}

		const auto end = std::chrono::high_resolution_clock::now();
		const auto elapsed_seconds = std::chrono::duration_cast<std::chrono::duration<double>>(end - start);
		state.SetIterationTime(elapsed_seconds.count());

		if (cpu_cache_temperature == CPUCacheTemperature::Cold)
		{
			// Move on to the next context and sample
			// We only move on to the next sample once every context has been touched
			current_context_index++;
			if (current_context_index >= k_num_copies)
			{
				current_context_index = 1;
				current_sample_index++;

				if (current_sample_index >= k_num_decompression_samples)
					current_sample_index = 0;


				// Flush the CPU code & data caches
				memset_impl(flush_buffer + k_vmem_padding, k_flush_buffer_size, flush_value++);

				// Warm up the code cache and output pose
				// See above
				{
					// We use the first context to warm things up
					acl::decompression_context<benchmark_transform_decompression_settings>& context = decompression_contexts[0];
					context.seek(0.0, acl::sample_rounding_policy::none);

					switch (decompression_function)
					{
					case DecompressionFunction::DecompressPose:
						context.decompress_tracks(pose_writer);
						break;
					case DecompressionFunction::DecompressBone:
						context.decompress_track(0, pose_writer);
						break;
					case DecompressionFunction::Memcpy:
						std::memcpy(pose_writer.get_vqvf_tracks(), decompression_instances[0], pose_size);
						break;
					}
				}

				// Flush the CPU BTB cache
				flush_branch_prediction();
			}
		}
	}

	state.counters["Speed"] = benchmark::Counter(s_benchmark_state.pose_size, benchmark::Counter::kIsIterationInvariantRate, benchmark::Counter::OneK::kIs1024);
}

bool parse_metadata(const char* buffer, size_t buffer_size, std::string& out_clip_dir, std::vector<std::string>& out_clips)
{
	sjson::Parser parser(buffer, buffer_size);

	sjson::StringView clip_dir;
	parser.try_read("clip_dir", clip_dir, "");
	out_clip_dir = std::string(clip_dir.c_str(), clip_dir.size());

	if (!parser.array_begins("clips"))
		return false;

	while (!parser.try_array_ends())
	{
		sjson::StringView clip_filename;
		if (parser.read(&clip_filename, 1))
			out_clips.push_back(std::string(clip_filename.c_str(), clip_filename.size()));
	}

	if (!parser.remainder_is_comments_and_whitespace())
		return false;

	return true;
}

bool read_clip(const std::string& clip_dir, const std::string& clip, acl::iallocator& allocator, acl::compressed_tracks*& out_compressed_tracks)
{
	out_compressed_tracks = nullptr;

	std::string clip_filename;
	clip_filename = clip_dir;

#ifdef _WIN32
	clip_filename += '\\';
#else
	clip_filename += '/';
#endif

	clip_filename += clip;

	std::FILE* file = nullptr;

#ifdef _WIN32
	char path[64 * 1024] = { 0 };
	snprintf(path, acl::get_array_size(path), "\\\\?\\%s", clip_filename.c_str());
	fopen_s(&file, path, "rb");
#else
	file = fopen(clip_filename.c_str(), "rb");
#endif

	if (file == nullptr)
		return false;

	// Make sure to enable buffering with a large buffer
	const int setvbuf_result = setvbuf(file, NULL, _IOFBF, 1 * 1024 * 1024);
	if (setvbuf_result != 0)
	{
		fclose(file);
		return false;
	}

	const int fseek_result = fseek(file, 0, SEEK_END);
	if (fseek_result != 0)
	{
		fclose(file);
		return false;
	}

#ifdef _WIN32
	const size_t file_size = static_cast<size_t>(_ftelli64(file));
#else
	const size_t file_size = static_cast<size_t>(ftello(file));
#endif

	if (file_size == static_cast<size_t>(-1L))
	{
		fclose(file);
		return false;
	}

	rewind(file);

	char* buffer = (char*)allocator.allocate(file_size);
	const size_t result = fread(buffer, 1, file_size, file);
	fclose(file);

	if (result != file_size)
	{
		allocator.deallocate(buffer, file_size);
		return false;
	}

	out_compressed_tracks = acl::acl_impl::bit_cast<acl::compressed_tracks*>(buffer);
	return true;
}

bool prepare_clip(const std::string& clip_name, const acl::compressed_tracks& raw_tracks, std::vector<acl::compressed_tracks*>& out_compressed_clips)
{
#if defined(ACL_IMPL_BENCHMARK_DECOMPRESSION)
	printf("Preparing clip %s ...\n", clip_name.c_str());

	acl::error_result result = raw_tracks.is_valid(false);
	if (result.any())
	{
		printf("    Failed to validate clip!\n");
		return false;
	}

	// Compress our clip
	acl::track_array track_list;
	result = acl::convert_track_list(s_allocator, raw_tracks, track_list);
	if (result.any())
	{
		printf("    Failed to convert clip!\n");
		return false;
	}

	if (track_list.get_track_type() != acl::track_type8::vqvf)
	{
		printf("    Invalid clip track type!\n");
		return false;
	}

	// The benchmark data uses the deprecated legacy error metric, the data must not change
	ACL_IMPL_DEPRECATION_WARNING_PUSH
	acl::vqvf_transform_error_metric error_metric;
	ACL_IMPL_DEPRECATION_WARNING_POP

	// Pre-process
	{
		acl::pre_process_settings_t pre_process_settings;
		pre_process_settings.actions = acl::pre_process_actions::recommended;
		pre_process_settings.precision_policy = acl::pre_process_precision_policy::lossy;
		// The benchmark data uses the deprecated legacy error metric, the data must not change
		ACL_IMPL_DEPRECATION_WARNING_PUSH
		pre_process_settings.error_metric = &error_metric;
		ACL_IMPL_DEPRECATION_WARNING_POP

		result = acl::pre_process_track_list(s_allocator, pre_process_settings, track_list);
		if (result.any())
		{
			printf("    Failed to pre-process clip!\n");
			return false;
		}
	}

	acl::compression_settings settings = acl::get_default_compression_settings();
	ACL_IMPL_DEPRECATION_WARNING_PUSH
	settings.error_metric = &error_metric;
	ACL_IMPL_DEPRECATION_WARNING_POP

	acl::output_stats stats;

	acl::compressed_tracks* compressed_tracks = nullptr;
	result = acl::compress_track_list(s_allocator, track_list, settings, compressed_tracks, stats);
	if (result.any())
	{
		printf("    Failed to compress clip!\n");
		return false;
	}

	if (compressed_tracks->is_valid(false).any())
	{
		printf("    Invalid compressed clip!\n");
		return false;
	}

	// Dynamically register our benchmark
	benchmark::Benchmark* bench = benchmark::RegisterBenchmark(clip_name, benchmark_decompression);

	bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Forward, (int64_t)DecompressionFunction::DecompressPose, (int64_t)CPUCacheTemperature::Cold });
	bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Forward, (int64_t)DecompressionFunction::DecompressBone, (int64_t)CPUCacheTemperature::Cold });

	// These are for debugging purposes and aren't measured as often
	// By design, ACL's performance should be consistent regardless of the playback direction
	//bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Forward, (int64_t)DecompressionFunction::Memcpy, (int64_t)CPUCacheTemperature::Cold });
	//bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Backward, (int64_t)DecompressionFunction::DecompressPose, (int64_t)CPUCacheTemperature::Cold });
	//bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Backward, (int64_t)DecompressionFunction::DecompressBone, (int64_t)CPUCacheTemperature::Cold });
	//bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Random, (int64_t)DecompressionFunction::DecompressPose, (int64_t)CPUCacheTemperature::Cold });
	//bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Random, (int64_t)DecompressionFunction::DecompressBone, (int64_t)CPUCacheTemperature::Cold });

	// With Warm CPU Cache
	//bench->Args({ acl::acl_impl::bit_cast<int64_t>(compressed_tracks), (int64_t)PlaybackDirection::Forward, (int64_t)DecompressionFunction::DecompressPose, (int64_t)CPUCacheTemperature::Warm });

	// Name our arguments
	bench->ArgNames({ "", "Dir", "Func", "Temp" });

	// Sometimes the numbers are slightly different from run to run, we'll run a few times
	bench->Repetitions(3);

	// Our benchmark has a very low standard deviation, there is no need to run 100k+ times
	bench->Iterations(10000);

	// Use manual timing since we clear the CPU cache explicitly
	bench->UseManualTime();

	// Add min/max tracking
	bench->ComputeStatistics("min", [](const std::vector<double>& v) { return *std::min_element(std::begin(v), std::end(v)); });
	bench->ComputeStatistics("max", [](const std::vector<double>& v) { return *std::max_element(std::begin(v), std::end(v)); });

	out_compressed_clips.push_back(compressed_tracks);
	s_benchmark_state.all_clips.push_back(compressed_tracks);
#else
	(void)clip_name;
	(void)raw_tracks;
	(void)out_compressed_clips;
#endif

	return true;
}
