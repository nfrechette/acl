include(CheckCXXCompilerFlag)

# Adds the compiler flags of the x86 and x64 instruction set level (ACL_ISA_LEVEL) and of AVX (USE_AVX_INSTRUCTIONS).
#    - baseline: SSE2
#    - v2: SSE4.2 and POPCNT (x86-64-v2), and AVX with USE_AVX_INSTRUCTIONS. Windows 11 requires this level.
#    - v3: AVX, AVX2, FMA, BMI1, BMI2, LZCNT, MOVBE, and F16C (x86-64-v3)
# The flags name each instruction set explicitly: the -march=x86-64-v2 and -march=x86-64-v3 names
# need GCC 11 or Clang 12, and make.py supports older compilers.
# ACL selects popcnt, lzcnt, and BMI from the macros that these flags define, see acl/config.h.
macro(setup_isa_flags _project_name)
	if(NOT ACL_ISA_LEVEL STREQUAL "baseline" AND NOT ACL_ISA_LEVEL STREQUAL "v2" AND NOT ACL_ISA_LEVEL STREQUAL "v3")
		message(FATAL_ERROR "ACL_ISA_LEVEL is '${ACL_ISA_LEVEL}', which is not baseline, v2, or v3")
	endif()

	if(USE_SIMD_INSTRUCTIONS AND (CPU_INSTRUCTION_SET STREQUAL "x86" OR CPU_INSTRUCTION_SET STREQUAL "x64"))
		if(USE_AVX_INSTRUCTIONS AND ACL_ISA_LEVEL STREQUAL "baseline")
			# Each processor with AVX also has SSE4.2 and POPCNT
			message(FATAL_ERROR "USE_AVX_INSTRUCTIONS needs ACL_ISA_LEVEL v2 or v3, but it is baseline")
		endif()

		if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
			if(ACL_ISA_LEVEL STREQUAL "v3")
				target_compile_options(${_project_name} PRIVATE "/arch:AVX2")
			elseif(ACL_ISA_LEVEL STREQUAL "v2")
				if(USE_AVX_INSTRUCTIONS)
					target_compile_options(${_project_name} PRIVATE "/arch:AVX")
				else()
					# The x86 compiler and older x64 compilers do not accept /arch:SSE4.2.
					# Without it, MSVC uses the SSE4 instructions only in the intrinsics of the code.
					check_cxx_compiler_flag("/arch:SSE4.2" ACL_MSVC_HAS_ARCH_SSE42)
					if(ACL_MSVC_HAS_ARCH_SSE42)
						target_compile_options(${_project_name} PRIVATE "/arch:SSE4.2")
					endif()

					# MSVC defines no macro for /arch:SSE4.2. Define the macros that Clang and GCC define
					# with -msse4.2: RTM selects its SSE4 code with them, and ACL selects popcnt.
					target_compile_definitions(${_project_name} PRIVATE __SSE3__ __SSSE3__ __SSE4_1__ __SSE4_2__)
				endif()
			endif()
		else()
			# GCC, Clang, and clang-cl
			if(ACL_ISA_LEVEL STREQUAL "v3")
				target_compile_options(${_project_name} PRIVATE "-mavx2" "-mfma" "-mbmi" "-mbmi2" "-mlzcnt" "-mmovbe" "-mf16c" "-mpopcnt")
			elseif(ACL_ISA_LEVEL STREQUAL "v2")
				if(USE_AVX_INSTRUCTIONS)
					target_compile_options(${_project_name} PRIVATE "-mavx" "-mpopcnt")
				else()
					target_compile_options(${_project_name} PRIVATE "-msse4.2" "-mpopcnt")
				endif()
			else()
				target_compile_options(${_project_name} PRIVATE "-msse2")
			endif()
		endif()
	endif()
endmacro()

macro(setup_default_compiler_flags _project_name)
	if(MSVC)
		# Replace some default compiler switches and add new ones
		STRING(REPLACE "/GR" "" CMAKE_CXX_FLAGS ${CMAKE_CXX_FLAGS})			# Disable RTTI
		if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR BUILD_BENCHMARK_EXE)
			STRING(REPLACE "/W3" "/W4" CMAKE_CXX_FLAGS ${CMAKE_CXX_FLAGS})			# Enable level 4 warnings
		else()
			if(MSVC_VERSION GREATER 1920 AND ENABLE_ALL_WARNINGS)
				# VS2019 and above
				STRING(REPLACE "/W3" "/Wall" CMAKE_CXX_FLAGS ${CMAKE_CXX_FLAGS})	# Enable all warnings
			else()
				STRING(REPLACE "/W3" "/W4" CMAKE_CXX_FLAGS ${CMAKE_CXX_FLAGS})		# Enable level 4 warnings
			endif()
		endif()
		target_compile_options(${_project_name} PRIVATE /Zi)				# Add debug info
		target_compile_options(${_project_name} PRIVATE /Oi)				# Generate intrinsic functions
		target_compile_options(${_project_name} PRIVATE /WX)				# Treat warnings as errors
		target_compile_options(${_project_name} PRIVATE /MP)				# Enable parallel compilation

		if(MSVC_VERSION GREATER 1900)
			# VS2017 and above
			target_compile_options(${_project_name} PRIVATE /permissive-)
		endif()

		if(USE_SIMD_INSTRUCTIONS)
			setup_isa_flags(${_project_name})
		else()
			add_definitions(-DRTM_NO_INTRINSICS)
		endif()

		# Disable various warnings that are harmless
		target_compile_options(${_project_name} PRIVATE /wd4514)			# Unreferenced inline function removed
		target_compile_options(${_project_name} PRIVATE /wd4619)			# No warning with specified number
		target_compile_options(${_project_name} PRIVATE /wd4820)			# Padding added after data member
		target_compile_options(${_project_name} PRIVATE /wd4710)			# Function not inlined
		target_compile_options(${_project_name} PRIVATE /wd4711)			# Function selected for automatic inlining
		target_compile_options(${_project_name} PRIVATE /wd4738)			# Storing 32-bit float in memory leads to rounding (x86)
		target_compile_options(${_project_name} PRIVATE /wd4746)			# Volatile access
		target_compile_options(${_project_name} PRIVATE /wd5045)			# Spectre mitigation for memory load

		if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
			target_compile_options(${_project_name} PRIVATE -Wno-c++98-compat)				# No need to support C++98
			target_compile_options(${_project_name} PRIVATE -Wno-c++98-compat-pedantic)		# No need to support C++98

			if(SHOW_COMPILED_FILE_NAMES)
				target_compile_options(${_project_name} PRIVATE /showFilenames)		# Print the name of each compiled file, as MSVC does
			endif()
		endif()

		# Add linker flags
		set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /DEBUG")
	else()
		# TODO: Handle OS X properly: https://stackoverflow.com/questions/5334095/cmake-multiarchitecture-compilation
		if(CPU_INSTRUCTION_SET MATCHES "x86")
			target_compile_options(${_project_name} PRIVATE "-m32")
			target_link_libraries(${_project_name} PRIVATE "-m32")
		elseif(CPU_INSTRUCTION_SET MATCHES "x64")
			target_compile_options(${_project_name} PRIVATE "-m64")
			target_link_libraries(${_project_name} PRIVATE "-m64")
		endif()

		if(CPU_INSTRUCTION_SET MATCHES "x86" OR CPU_INSTRUCTION_SET MATCHES "x64")
			if(USE_SIMD_INSTRUCTIONS)
				setup_isa_flags(${_project_name})
			else()
				add_definitions(-DRTM_NO_INTRINSICS)
				if(CPU_INSTRUCTION_SET MATCHES "x86")
					# On x86 without SSE, GCC defaults to -fexcess-precision=fast in C++ and keeps 80-bit x87 precision.
					# Force standard rounding so float and double operations match IEEE 754 precision.
					check_cxx_compiler_flag("-fexcess-precision=standard" ACL_HAS_EXCESS_PRECISION_STANDARD)
					if(ACL_HAS_EXCESS_PRECISION_STANDARD)
						target_compile_options(${_project_name} PRIVATE "-fexcess-precision=standard")
					endif()
				endif()
			endif()
		else()
			if(USE_SIMD_INSTRUCTIONS)
				if(CPU_INSTRUCTION_SET MATCHES "armv7")
					target_compile_options(${_project_name} PRIVATE "-mfpu=neon")	# Linux armhf compilers do not enable NEON by default
				endif()
			else()
				add_definitions(-DRTM_NO_INTRINSICS)
			endif()
		endif()

		target_compile_options(${_project_name} PRIVATE -Wall -Wextra)		# Enable all warnings
		target_compile_options(${_project_name} PRIVATE -Wshadow)			# Enable shadowing warnings
		target_compile_options(${_project_name} PRIVATE -Werror)			# Treat warnings as errors

		target_compile_options(${_project_name} PRIVATE -fno-fast-math)		# Disable fast math

		# Disable various warnings that are harmless
		if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
			target_compile_options(${_project_name} PRIVATE -Wno-c++98-compat)	# No need to support C++98
		elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
			if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
				target_compile_options(${_project_name} PRIVATE -Wno-attributes)	# False positive with earlier versions of GCC
			endif()
		endif()

		if (PLATFORM_EMSCRIPTEN)
			# Remove '-g' from compilation flags since it sometimes crashes the compiler
			string(REPLACE "-g" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
			string(REPLACE "-g" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
		else()
			target_compile_options(${_project_name} PRIVATE -g)					# Enable debug symbols
		endif()

		# Link against the atomic library with x86 clang 4 and 5
		if(CPU_INSTRUCTION_SET MATCHES "x86" AND CLANG_VERSION_MAJOR VERSION_LESS 5 AND NOT PLATFORM_OSX)
			target_link_libraries(${_project_name} PRIVATE "-latomic")
		endif()
	endif()
endmacro()
