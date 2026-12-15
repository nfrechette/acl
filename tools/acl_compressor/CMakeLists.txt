project(acl_compressor_root NONE)

if(PLATFORM_ANDROID_GRADLE)
	add_subdirectory("${PROJECT_SOURCE_DIR}/main_android")
elseif(PLATFORM_ANDROID)
	# With the NDK CMake toolchain, we build only the unit tests: on Android, acl_compressor reads
	# its clip from a buffer that the regression tester app gives it, not from a file
elseif(PLATFORM_IOS)
	add_subdirectory("${PROJECT_SOURCE_DIR}/main_ios")
elseif(PLATFORM_EMSCRIPTEN)
	add_subdirectory("${PROJECT_SOURCE_DIR}/main_emscripten")
else()
	add_subdirectory("${PROJECT_SOURCE_DIR}/main_generic")
endif()
