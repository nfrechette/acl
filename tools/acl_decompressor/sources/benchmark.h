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

#include <acl/core/ansi_allocator.h>
#include <acl/core/compressed_tracks.h>

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

// Whether or not to enable the decompression benchmarks
#define ACL_IMPL_BENCHMARK_DECOMPRESSION

// Whether or not to enable the bit set iteration benchmarks
//#define ACL_IMPL_BENCHMARK_BIT_SET_ITERATION

// Whether or not to enable the unpacking benchmarks
//#define ACL_IMPL_BENCHMARK_UNPACKING

// Whether or not to enable BTB flushing (slow to compile)
//#define ACL_IMPL_BENCHMARK_ENABLE_BTB_FLUSH

// The number of other clips that the cold benchmark decompresses before each measurement.
// In a game, the decompression of a clip usually follows the decompression of a different clip.
// The other clips give the branch predictor the same type of history. The benchmark does not measure them.
// With 0, the branch predictor holds only the history of the clip that the benchmark measures.
#if !defined(ACL_IMPL_BENCHMARK_NUM_OTHER_CLIPS)
	#define ACL_IMPL_BENCHMARK_NUM_OTHER_CLIPS 0
#endif

extern acl::ansi_allocator s_allocator;

// Tells the OS to run the calling thread on a performance core, when the OS has a method for it.
// On Linux and Android, it pins the calling thread to the allowed core with the highest maximum frequency.
// Returns false when the OS rejects the request.
bool request_performance_core();

void clear_benchmark_state();

bool parse_metadata(const char* buffer, size_t buffer_size, std::string& out_clip_dir, std::vector<std::string>& out_clips);

bool read_clip(const std::string& clip_dir, const std::string& clip, acl::iallocator& allocator, acl::compressed_tracks*& out_compressed_tracks);

bool prepare_clip(const std::string& clip_name, const acl::compressed_tracks& raw_tracks, std::vector<acl::compressed_tracks*>& out_compressed_clips);
