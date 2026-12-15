project(acl_unit_tests CXX)

include_directories("${PROJECT_SOURCE_DIR}/../../includes")
include_directories("${PROJECT_SOURCE_DIR}/../../external/rtm/includes")
include_directories("${PROJECT_SOURCE_DIR}/../../external/sjson-cpp/includes")
include_directories("${PROJECT_SOURCE_DIR}/../../external/catch2/single_include")
include_directories("${PROJECT_SOURCE_DIR}/../sources")

# Grab all of our test source files
file(GLOB_RECURSE ALL_TEST_SOURCE_FILES LIST_DIRECTORIES false
	${PROJECT_SOURCE_DIR}/../sources/*.h
	${PROJECT_SOURCE_DIR}/../sources/*.cpp)

create_source_groups("${ALL_TEST_SOURCE_FILES}" ${PROJECT_SOURCE_DIR}/..)

# Grab all of our main source files
file(GLOB_RECURSE ALL_MAIN_SOURCE_FILES LIST_DIRECTORIES false
	${PROJECT_SOURCE_DIR}/*.cpp)

create_source_groups("${ALL_MAIN_SOURCE_FILES}" ${PROJECT_SOURCE_DIR})

add_executable(${PROJECT_NAME} ${ALL_TEST_SOURCE_FILES} ${ALL_MAIN_SOURCE_FILES})

if(CMAKE_GENERATOR STREQUAL "Xcode")
	# Xcode links with '-no_adhoc_codesign' and signs the executable after the post-build commands.
	# On arm64, the OS stops an executable without a signature, so catch_discover_tests finds no tests.
	# Do not let Xcode sign the executable: the linker then signs it ad hoc, before the post-build commands.
	set_property(TARGET ${PROJECT_NAME} PROPERTY XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
endif()

if(NOT IS_CROSS_COMPILING OR CMAKE_CROSSCOMPILING_EMULATOR)
	# Detect the unit tests only when we can run them: natively, or with the emulator of the toolchain
	list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/../../external/catch2/contrib")
	include(CTest)
	include(Catch)
	catch_discover_tests(${PROJECT_NAME})
endif()

setup_default_compiler_flags(${PROJECT_NAME})

if(PLATFORM_ANDROID)
	# On Android, Catch2 writes its debug output with __android_log_write
	target_link_libraries(${PROJECT_NAME} PRIVATE log)
endif()

if(MSVC)
	if(CPU_INSTRUCTION_SET MATCHES "arm64")
		# Exceptions are not enabled by default for ARM targets, enable them
		target_compile_options(${PROJECT_NAME} PRIVATE /EHsc)
	endif()
endif()

# Throw on failure to allow us to catch them and recover
add_definitions(-DACL_ON_ASSERT_THROW)
add_definitions(-DRTM_ON_ASSERT_THROW)
add_definitions(-DSJSON_CPP_ON_ASSERT_THROW)

# Enable sjson-cpp usage to test IO
add_definitions(-DACL_USE_SJSON)

# Enable ANSI heap debug checks
add_definitions(-DACL_ALLOCATOR_TRACK_NUM_ALLOCATIONS)
add_definitions(-DACL_ALLOCATOR_TRACK_ALL_ALLOCATIONS)

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin)
