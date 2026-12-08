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

// Included only once from config.h

#include <rtm/impl/detect_arch.h>
#include <rtm/impl/detect_compiler.h>

// The code below tests the macros of the compiler directly. config.h is often the first header that a
// translation unit includes, thus the SIMD macros of RTM (for example RTM_AVX_INTRINSICS) are not defined yet.

// popcnt/lzcnt intrinsic support
#if !defined(ACL_USE_POPCOUNT) && !defined(RTM_NO_INTRINSICS)
	// TODO: Enable this for other publicly available console defines as well
	#if defined(_DURANGO) || defined(_XBOX_ONE)
		// Enable pop-count type instructions on Xbox One
		#define ACL_USE_POPCOUNT
	#endif
#endif

#if defined(ACL_USE_POPCOUNT)
	#if !(defined(RTM_ARCH_X86) || defined(RTM_ARCH_X64))
		static_assert(false, "ACL_USE_POPCOUNT can only be used on x86/x64 architectures");
	#endif
#endif

// ACL_IMPL_USE_POPCNT and ACL_IMPL_USE_LZCNT select the popcnt and lzcnt instructions separately.
// x86-64-v2 (SSE4.2) has popcnt, but only x86-64-v3 (AVX2) has lzcnt. On a processor without lzcnt,
// the lzcnt instruction runs as bsr and returns a wrong result: it does not fault.
#if defined(ACL_USE_POPCOUNT)
	// ACL_USE_POPCOUNT selects both instructions, as in previous releases
	#define ACL_IMPL_USE_POPCNT
	#define ACL_IMPL_USE_LZCNT
#elif !defined(RTM_NO_INTRINSICS) && (defined(RTM_ARCH_X86) || defined(RTM_ARCH_X64))
	// Clang and GCC define __POPCNT__ with -mpopcnt, -msse4.2, or -march=x86-64-v2 and later.
	// MSVC does not define __POPCNT__: each processor with SSE4.2 or AVX has popcnt.
	// MSVC defines __AVX__ with /arch:AVX, but it defines no macro for /arch:SSE4.2: the integration defines __SSE4_2__.
	#if defined(__POPCNT__) || (defined(RTM_COMPILER_MSVC) && (defined(__SSE4_2__) || defined(__AVX__)))
		#define ACL_IMPL_USE_POPCNT
	#endif

	// Clang and GCC define __LZCNT__ with -mlzcnt or -march=x86-64-v3 and later.
	// MSVC does not define __LZCNT__: each processor with AVX2 has lzcnt.
	#if defined(__LZCNT__) || (defined(RTM_COMPILER_MSVC) && defined(__AVX2__))
		#define ACL_IMPL_USE_LZCNT
	#endif
#endif

// BMI intrinsic support
#if !defined(ACL_BMI_INTRINSICS) && !defined(RTM_NO_INTRINSICS)
	// TODO: Enable this for other publicly available console defines as well
	#if defined(_DURANGO) || defined(_XBOX_ONE)
		// Enable BMI type instructions on Xbox One
		#define ACL_BMI_INTRINSICS
	#elif defined(__BMI__)
		// Clang and GCC define __BMI__ when -mbmi or -march=x86-64-v3 is used
		#define ACL_BMI_INTRINSICS
	#elif defined(RTM_COMPILER_MSVC) && defined(__AVX2__)
		// MSVC does not define __BMI__: each processor with AVX2 has BMI1.
		// A processor with AVX but without AVX2 can lack BMI1 (for example Sandy Bridge and Ivy Bridge),
		// and the andn instruction faults there.
		#define ACL_BMI_INTRINSICS
	#endif
#endif

#if defined(ACL_BMI_INTRINSICS)
	#if !(defined(RTM_ARCH_X86) || defined(RTM_ARCH_X64))
		static_assert(false, "ACL_BMI_INTRINSICS can only be used on x86/x64 architectures");
	#endif
#endif
