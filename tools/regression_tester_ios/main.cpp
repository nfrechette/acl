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

#include "ios_app.h"

#include <CoreFoundation/CoreFoundation.h>

#include <pthread.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <fstream>
#include <sstream>

#include <sjson/parser.h>

#include <acl_compressor.h>

static int get_bundle_resource_path(const char* resource_filename, char* out_path, size_t path_max_size)
{
	CFStringRef resource_filename_str = CFStringCreateWithCString(nullptr, resource_filename, kCFStringEncodingUTF8);
	CFURLRef resource_url = CFBundleCopyResourceURL(CFBundleGetMainBundle(), resource_filename_str, nullptr, nullptr);
	CFRelease(resource_filename_str);
	if (!resource_url)
		return -1040;
	Boolean result = CFURLGetFileSystemRepresentation(resource_url, true, (unsigned char*)out_path, path_max_size);
	CFRelease(resource_url);
	if (!result)
		return -1050;
	return 0;
}

static int parse_metadata(const char* buffer, size_t buffer_size, std::vector<std::string>& out_configs, std::vector<std::string>& out_clips)
{
	sjson::Parser parser(buffer, buffer_size);

	if (!parser.array_begins("configs"))
		return -100;

	while (!parser.try_array_ends())
	{
		sjson::StringView config_filename;
		if (parser.read(&config_filename, 1))
			out_configs.push_back(std::string(config_filename.c_str(), config_filename.size()));
	}

	if (!parser.array_begins("clips"))
		return -500;

	while (!parser.try_array_ends())
	{
		sjson::StringView clip_filename;
		if (parser.read(&clip_filename, 1))
			out_clips.push_back(std::string(clip_filename.c_str(), clip_filename.size()));
	}

	if (!parser.remainder_is_comments_and_whitespace())
		return -1000;

	return 0;
}

static int read_metadata(std::vector<std::string>& out_configs, std::vector<std::string>& out_clips)
{
	char metadata_path[1024];
	int result = get_bundle_resource_path("metadata.sjson", metadata_path, sizeof(metadata_path));
	if (result != 0)
		return result;

	std::ifstream t(metadata_path);
	std::stringstream buffer;
	buffer << t.rdbuf();
	std::string str = buffer.str();

	result = parse_metadata(str.c_str(), str.size(), out_configs, out_clips);
	if (result != 0)
		printf("Failed to parse metadata\n");

	return result;
}

// The regression tests run on worker threads. Each worker uses the same stack size as the app thread (see 'ios_app.mm').
static constexpr size_t k_worker_stack_size = 8 * 1024 * 1024;

// Optional launch argument: the number of threads that run the regression tests (default: one for each core)
static constexpr const char* k_num_threads_option = "-num_threads=";

struct clip_entry_t
{
	std::string filename;
	std::string path;
	off_t size = 0;
};

// The state that the threads share while they test one configuration
struct config_job_t
{
	const char* config_path = nullptr;
	const std::vector<clip_entry_t>* clips = nullptr;

	// The index of the next clip to test
	std::atomic<int> next_clip_index;

	// The mutex protects the counters below and keeps the progress lines in order
	std::mutex progress_mutex;
	int num_completed = 0;
	int num_failed = 0;

	config_job_t() : next_clip_index(0) {}
};

static void* run_config_job(void* user_data)
{
	config_job_t& job = *static_cast<config_job_t*>(user_data);
	const std::vector<clip_entry_t>& clips = *job.clips;
	const int num_clips = (int)clips.size();

	// 'main_impl' reads its options from argv: each thread has its own argument buffers
	char argv_0_executable_name[64];
	char argv_1_regression_test[64];
	char argv_2_config_path[1024];
	char argv_3_clip_path[1024];
	char* compressor_argv[4] = { argv_0_executable_name, argv_1_regression_test, argv_2_config_path, argv_3_clip_path };
	snprintf(argv_0_executable_name, sizeof(argv_0_executable_name), "iOS Bundle");
	snprintf(argv_1_regression_test, sizeof(argv_1_regression_test), "-test");
	snprintf(argv_2_config_path, sizeof(argv_2_config_path), "-config=%s", job.config_path);

	while (true)
	{
		const int clip_index = job.next_clip_index.fetch_add(1);
		if (clip_index >= num_clips)
			break;

		const clip_entry_t& clip = clips[clip_index];
		snprintf(argv_3_clip_path, sizeof(argv_3_clip_path), "-acl=%s", clip.path.c_str());

		const int result = main_impl(4, compressor_argv);

		std::lock_guard<std::mutex> lock(job.progress_mutex);
		job.num_completed++;

		if (result != 0)
		{
			job.num_failed++;
			printf("Failed regression test for clip: %s (%d / %d)\n", clip.filename.c_str(), job.num_completed, num_clips);
		}
		else
			printf("Successful regression test for clip: %s (%d / %d)\n", clip.filename.c_str(), job.num_completed, num_clips);
	}

	return nullptr;
}

static int get_num_threads(int argc, char* argv[])
{
	int num_threads = (int)std::thread::hardware_concurrency();

	const size_t option_length = std::strlen(k_num_threads_option);
	for (int arg_index = 1; arg_index < argc; ++arg_index)
	{
		if (std::strncmp(argv[arg_index], k_num_threads_option, option_length) == 0)
			num_threads = std::atoi(argv[arg_index] + option_length);
	}

	return std::max<int>(num_threads, 1);
}

// Tests all the clips with one configuration, returns the number of failures
static int run_config(const char* config_path, const std::vector<clip_entry_t>& clips, int num_threads)
{
	config_job_t job;
	job.config_path = config_path;
	job.clips = &clips;

	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, k_worker_stack_size);

	// The current thread is also a worker
	std::vector<pthread_t> threads;
	for (int thread_index = 1; thread_index < num_threads; ++thread_index)
	{
		pthread_t thread;
		if (pthread_create(&thread, &attr, &run_config_job, &job) != 0)
		{
			printf("Failed to start a worker thread, %d threads run the regression tests\n", thread_index);
			break;
		}

		threads.push_back(thread);
	}

	pthread_attr_destroy(&attr);

	run_config_job(&job);

	for (pthread_t thread : threads)
		pthread_join(thread, nullptr);

	return job.num_failed;
}

int run_ios_app(int argc, char* argv[])
{
	std::vector<std::string> configs;
	std::vector<std::string> clip_filenames;
	int result = read_metadata(configs, clip_filenames);
	if (result != 0)
		return result;

	std::vector<clip_entry_t> clips;
	for (const std::string& clip_filename : clip_filenames)
	{
		char clip_path[1024];
		if (get_bundle_resource_path(clip_filename.c_str(), clip_path, sizeof(clip_path)) != 0)
		{
			printf("Failed to find the clip: %s\n", clip_filename.c_str());
			continue;
		}

		clip_entry_t clip;
		clip.filename = clip_filename;
		clip.path = clip_path;

		struct stat clip_stat;
		if (stat(clip_path, &clip_stat) == 0)
			clip.size = clip_stat.st_size;

		clips.push_back(clip);
	}

	// Test the large clips first: the threads then have a more even load at the end
	std::stable_sort(clips.begin(), clips.end(), [](const clip_entry_t& lhs, const clip_entry_t& rhs) { return lhs.size > rhs.size; });

	const int num_configs = (int)configs.size();
	const int num_clips = (int)clips.size();
	const int num_threads = std::min<int>(get_num_threads(argc, argv), std::max<int>(num_clips, 1));
	printf("Using %d threads\n", num_threads);

	int num_failed_regression_tests = 0;

	const auto start_time = std::chrono::steady_clock::now();

	for (int config_index = 0; config_index < num_configs; ++config_index)
	{
		const std::string& config_filename = configs[config_index];
		printf("Performing regression tests for configuration: %s (%d / %d)\n", config_filename.c_str(), config_index + 1, num_configs);

		char config_path[1024];
		if (get_bundle_resource_path(config_filename.c_str(), config_path, sizeof(config_path)) != 0)
		{
			printf("Failed to find the configuration: %s\n", config_filename.c_str());
			continue;
		}

		const auto config_start_time = std::chrono::steady_clock::now();

		num_failed_regression_tests += run_config(config_path, clips, num_threads);

		const std::chrono::duration<double> config_elapsed_time = std::chrono::steady_clock::now() - config_start_time;
		printf("Done in %.2f seconds\n", config_elapsed_time.count());
	}

	const std::chrono::duration<double> elapsed_time = std::chrono::steady_clock::now() - start_time;

	if (num_failed_regression_tests != 0)
		printf("Number of regression test failures: %d\n", num_failed_regression_tests);

	printf("All the regression tests are done in %.2f seconds\n", elapsed_time.count());
	printf("Done!\n");

	return num_failed_regression_tests;
}
