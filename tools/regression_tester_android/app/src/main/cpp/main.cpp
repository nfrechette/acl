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

#include <jni.h>

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sjson/parser.h>

#include <acl_compressor.h>

static int load_file(AAssetManager* asset_manager, const char* filename, void*& out_buffer, size_t& out_buffer_size)
{
	AAsset* asset = AAssetManager_open(asset_manager, filename, AASSET_MODE_UNKNOWN);
	if (asset == nullptr)
	{
		__android_log_print(ANDROID_LOG_ERROR, "acl", "%s not found", filename);
		return -1;
	}

	off_t size = AAsset_getLength(asset);
	out_buffer = (char*)malloc(sizeof(char) * size);
	out_buffer_size = sizeof(char) * size;
	AAsset_read(asset, out_buffer, size);

	AAsset_close(asset);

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

static int read_metadata(AAssetManager* asset_manager, std::vector<std::string>& out_configs, std::vector<std::string>& out_clips)
{
	void* buffer;
	size_t buffer_size;
	int result = load_file(asset_manager, "metadata.sjson", buffer, buffer_size);
	if (result != 0)
		return result;

	result = parse_metadata((const char*)buffer, buffer_size, out_configs, out_clips);
	if (result != 0)
		__android_log_print(ANDROID_LOG_ERROR, "acl", "Failed to parse metadata");

	free(buffer);
	return result;
}

// The regression tests run on worker threads. Each worker uses the same stack size as the desktop main thread.
static constexpr size_t k_worker_stack_size = 8 * 1024 * 1024;

struct file_buffer_t
{
	std::string filename;
	void* buffer = nullptr;
	size_t size = 0;
};

// The state that the threads share while they test one configuration
struct config_job_t
{
	const file_buffer_t* config = nullptr;
	const std::vector<file_buffer_t>* clips = nullptr;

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
	const std::vector<file_buffer_t>& clips = *job.clips;
	const int num_clips = (int)clips.size();

	// 'main_impl' reads its options from argv: each thread has its own argument buffers
	char argv_0_executable_name[64];
	char argv_1_regression_test[64];
	char argv_2_config_buffer[64];
	char argv_3_clip_buffer[64];
	char* argv[4] = { argv_0_executable_name, argv_1_regression_test, argv_2_config_buffer, argv_3_clip_buffer };
	snprintf(argv_0_executable_name, sizeof(argv_0_executable_name), "Android APK");
	snprintf(argv_1_regression_test, sizeof(argv_1_regression_test), "-test");
	snprintf(argv_2_config_buffer, sizeof(argv_2_config_buffer), "-config=@%u,%p", (uint32_t)job.config->size, job.config->buffer);

	while (true)
	{
		const int clip_index = job.next_clip_index.fetch_add(1);
		if (clip_index >= num_clips)
			break;

		const file_buffer_t& clip = clips[clip_index];
		const int is_input_acl_bin_file = is_acl_bin_file(clip.filename.c_str()) ? 1 : 0;
		snprintf(argv_3_clip_buffer, sizeof(argv_3_clip_buffer), "-acl=@%u,%p,%d", (uint32_t)clip.size, clip.buffer, is_input_acl_bin_file);

		const int result = main_impl(4, argv);

		std::lock_guard<std::mutex> lock(job.progress_mutex);
		job.num_completed++;

		if (result != 0)
		{
			job.num_failed++;
			__android_log_print(ANDROID_LOG_ERROR, "acl", "Failed regression test for clip: %s (%d / %d)", clip.filename.c_str(), job.num_completed, num_clips);
		}
		else
			__android_log_print(ANDROID_LOG_INFO, "acl", "Successful regression test for clip: %s (%d / %d)", clip.filename.c_str(), job.num_completed, num_clips);
	}

	return nullptr;
}

// Tests all the clips with one configuration, returns the number of failures
static int run_config(const file_buffer_t& config, const std::vector<file_buffer_t>& clips, int num_threads)
{
	config_job_t job;
	job.config = &config;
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
			__android_log_print(ANDROID_LOG_ERROR, "acl", "Failed to start a worker thread, %d threads run the regression tests", thread_index);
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

// Tests all the clips with each configuration, returns the number of failures.
// A value of 0 or less for 'num_threads' uses one thread for each core.
static int run_regression_tests(const std::vector<file_buffer_t>& configs, std::vector<file_buffer_t>& clips, int num_threads)
{
	// Test the large clips first: the threads then have a more even load at the end
	std::stable_sort(clips.begin(), clips.end(), [](const file_buffer_t& lhs, const file_buffer_t& rhs) { return lhs.size > rhs.size; });

	if (num_threads <= 0)
		num_threads = (int)std::thread::hardware_concurrency();

	const int num_configs = (int)configs.size();
	const int num_clips = (int)clips.size();
	num_threads = std::min<int>(std::max<int>(num_threads, 1), std::max<int>(num_clips, 1));
	__android_log_print(ANDROID_LOG_INFO, "acl", "Using %d threads", num_threads);

	int num_failed_regression_tests = 0;

	const auto start_time = std::chrono::steady_clock::now();

	for (int config_index = 0; config_index < num_configs; ++config_index)
	{
		const file_buffer_t& config = configs[config_index];
		__android_log_print(ANDROID_LOG_INFO, "acl", "Performing regression tests for configuration: %s (%d / %d)", config.filename.c_str(), config_index + 1, num_configs);

		const auto config_start_time = std::chrono::steady_clock::now();

		num_failed_regression_tests += run_config(config, clips, num_threads);

		const std::chrono::duration<double> config_elapsed_time = std::chrono::steady_clock::now() - config_start_time;
		__android_log_print(ANDROID_LOG_INFO, "acl", "Done in %.2f seconds", config_elapsed_time.count());
	}

	const std::chrono::duration<double> elapsed_time = std::chrono::steady_clock::now() - start_time;

	if (num_failed_regression_tests != 0)
		__android_log_print(ANDROID_LOG_ERROR, "acl", "Number of regression test failures: %d", num_failed_regression_tests);

	__android_log_print(ANDROID_LOG_INFO, "acl", "All the regression tests are done in %.2f seconds", elapsed_time.count());
	__android_log_print(ANDROID_LOG_INFO, "acl", "Done!");

	return num_failed_regression_tests;
}

// Loads each file, skips the files that are not found
static std::vector<file_buffer_t> load_files(AAssetManager* asset_manager, const std::vector<std::string>& filenames)
{
	std::vector<file_buffer_t> files;
	for (const std::string& filename : filenames)
	{
		file_buffer_t file;
		file.filename = filename;
		if (load_file(asset_manager, filename.c_str(), file.buffer, file.size) == 0)
			files.push_back(file);
	}

	return files;
}

static void free_files(std::vector<file_buffer_t>& files)
{
	for (file_buffer_t& file : files)
		free(file.buffer);

	files.clear();
}

extern "C" jint Java_com_acl_regression_1tests_MainActivity_nativeMain(JNIEnv* env, jobject caller, jobject java_asset_manager, jint num_threads)
{
	(void)caller;

	AAssetManager* asset_manager = AAssetManager_fromJava(env, java_asset_manager);

	std::vector<std::string> config_filenames;
	std::vector<std::string> clip_filenames;
	int result = read_metadata(asset_manager, config_filenames, clip_filenames);
	if (result != 0)
		return result;

	// The app loads each file one time: the threads share the buffers, and 'main_impl' only reads them
	std::vector<file_buffer_t> configs = load_files(asset_manager, config_filenames);
	std::vector<file_buffer_t> clips = load_files(asset_manager, clip_filenames);

	const int num_failed_regression_tests = run_regression_tests(configs, clips, num_threads);

	free_files(clips);
	free_files(configs);

	return num_failed_regression_tests;
}
