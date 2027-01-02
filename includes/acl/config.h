#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2025 Nicholas Frechette & Animation Compression Library contributors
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

// This file gathers all defines that can be used to control ACL's behavior
// along with context.
// See docs/configuration_macros.md for a summary of each macro.

//////////////////////////////////////////////////////////////////////////
// This library uses a simple system to handle asserts. Asserts are fatal and must terminate
// otherwise the behavior is undefined if execution continues.
//
// A total of 4 behaviors are supported:
//    - We can print to stderr and abort
//    - We can throw and exception
//    - We can call a custom function
//    - Do nothing and strip the check at compile time (default behavior)
//
// Aborting:
//    In order to enable the aborting behavior, simply define the macro ACL_ON_ASSERT_ABORT:
//    #define ACL_ON_ASSERT_ABORT
//
// Throwing:
//    In order to enable the throwing behavior, simply define the macro ACL_ON_ASSERT_THROW:
//    #define ACL_ON_ASSERT_THROW
//    Note that the type of the exception thrown is acl::runtime_assert.
//
// Custom function:
//    In order to enable the custom function calling behavior, define the macro ACL_ON_ASSERT_CUSTOM
//    with the name of the function to call:
//    #define ACL_ON_ASSERT_CUSTOM on_custom_assert_impl
//    Note that the function signature is as follow:
//    void on_custom_assert_impl(const char* expression, int line, const char* file, const char* format, ...) {}
//
//    You can also define your own assert implementation by defining the ACL_ASSERT macro as well:
//    #define ACL_ON_ASSERT_CUSTOM
//    #define ACL_ASSERT(expression, format, ...) checkf(expression, ANSI_TO_TCHAR(format), #__VA_ARGS__)
//
//    [Custom String Format Specifier]
//    Note that if you use a custom function, you may need to override the ACL_ASSERT_STRING_FORMAT_SPECIFIER
//    to properly handle ANSI/Unicode support. The C++11 standard does not support a way to say that '%s'
//    always means an ANSI string (with 'const char*' as type). MSVC does support '%hs' but other compilers
//    do not.
//
// No checks:
//    By default if no macro mentioned above is defined, all asserts will be stripped
//    at compile time.
//////////////////////////////////////////////////////////////////////////

// You can uncomment one of these or specify it on the compilation command line
//#define ACL_ON_ASSERT_ABORT
//#define ACL_ON_ASSERT_THROW
//#define ACL_ON_ASSERT_CUSTOM(expression, line, file, format, ...) (void)expression

// See [Custom String Format Specifier] for details
#if !defined(ACL_ASSERT_STRING_FORMAT_SPECIFIER)
	#define ACL_ASSERT_STRING_FORMAT_SPECIFIER "%s"
#endif

// You can disable deprecation warnings by defining ACL_NO_DEPRECATION
//#define ACL_NO_DEPRECATION

// ACL uses the x86 popcnt instruction when the compiler targets it: with Clang and GCC when they define
// __POPCNT__ (for example with -mpopcnt or -march=x86-64-v2), and with MSVC with /arch:AVX or later.
// MSVC defines no macro for /arch:SSE4.2: with MSVC and SSE4.2, define __SSE4_2__ on the command line
// (also define __SSE3__, __SSSE3__, and __SSE4_1__ for the SSE4 code of RTM).
// ACL uses the x86 lzcnt instruction when the compiler targets it: with Clang and GCC when they define
// __LZCNT__ (for example with -mlzcnt or -march=x86-64-v3), and with MSVC with /arch:AVX2 or later.
// Windows 11 requires popcnt, but it does not require lzcnt.
//
// Define ACL_USE_POPCOUNT to use both popcnt and lzcnt with any compiler flags.
// Note that this is a hardware feature and if the CPU does not support it, the
// behavior is undefined. Make sure your platform supports it before enabling this.
// On a CPU without lzcnt, the lzcnt instruction runs as bsr and returns a wrong result.
// XboxOne and PlayStation 4 are both based on AMD Jaguar which supports this. New generations support it as well.
//#define ACL_USE_POPCOUNT

// x86 BMI intrinsic support can be enabled by defining ACL_BMI_INTRINSICS
// ACL defines it when the compiler targets BMI: with Clang and GCC when they define __BMI__
// (for example with -mbmi or -march=x86-64-v3), and with MSVC with /arch:AVX2 or later.
// Note that this is a hardware feature and if the CPU does not support it, the
// behavior is undefined. Make sure your platform supports it before enabling this.
// XboxOne and PlayStation 4 are both based on AMD Jaguar which supports this. New generations support it as well.
// Windows 11 does not require BMI: some CPUs with AVX do not have it (for example Sandy Bridge and Ivy Bridge).
//#define ACL_BMI_INTRINSICS

// Disables usage of 8-wide AVX when AVX is enabled
// This provides a small performance boost with modern AVX hardware but
// with older hardware that generates 2x uOps per 8-wide instruction, it
// can often yield a small performance loss (e.g. AMD Jaguar)
// 8-wide AVX is enabled by default when AVX is enabled
//#define ACL_NO_8_WIDE_AVX

// If you use C++20 or greater, you can use older C++11 std::memory_order entries by defining ACL_USE_CPP11_STD_MEMORY_ORDER.
// This is sometimes necessary if you compile with a modern compiler version but use an older stdlib
// that does not contain the necessary enum entries
//#define ACL_USE_CPP11_STD_MEMORY_ORDER

// With C++17 and later, ACL_NO_DISCARD is [[nodiscard]]. With an earlier version, it is empty.
// To use a different attribute, or none, define ACL_NO_DISCARD before you include ACL
//#define ACL_NO_DISCARD

////////////////////////////////////////////////////////////////////////////////
// Defines below are for development debugging/profiling purposes
////////////////////////////////////////////////////////////////////////////////

// When using the acl::ansi_allocator
// You can disable all allocator sanitizing by defining ACL_NO_ALLOCATOR_SANITIZING
//#define ACL_NO_ALLOCATOR_SANITIZING

// Enable this to prevent bind pose stripping
// This will set each default track value to the identity
//#define ACL_IMPL_DISABLE_BIND_POSE_STRIPPING

// Enable this to disable inlining
// This is handy to debug the code and to more easily view
// the generated assembly for each piece
//#define ACL_IMPL_ENABLE_DEBUG_FORCE_INLINE

// Controls the v02_03_99_0 layout of drop-component constant rotations (issue #579):
// 0: Option A - linear 8-wide SoA ([x0..7][y0..7][z0..7], partial tail [x0..r-1][y0..r-1][z0..r-1])
// 1: Option B - interleaved full 8-wide SoA ([x0, x2, x4, x6, x1, x3, x5, x7][y...][z...]) and linear partial tail
#if !defined(ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT)
	#define ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT 0
#endif

#if ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT != 0 && ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT != 1
	#error "ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT must be 0 (Option A) or 1 (Option B)"
#endif

/// Macro feature validation and auto-detection is implemented in its own header
#include "acl/core/impl/config.impl.h"
