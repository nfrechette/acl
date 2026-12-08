# Create groups for the test source files, this creates the proper directory structure under the
# Visual Studio filters
macro(create_source_groups _source_files _relative_directory)
	foreach(_file IN ITEMS ${_source_files})
		get_filename_component(_file_path "${_file}" PATH)
		file(RELATIVE_PATH _file_path_rel "${_relative_directory}" "${_file_path}")
		string(REPLACE "/" "\\" _group_path "${_file_path_rel}")
		string(REPLACE "..\\" "" _group_path "${_group_path}")
		source_group("${_group_path}" FILES "${_file}")
	endforeach()
endmacro()

# The shared entry point of the iOS apps
set(ACL_IOS_APP_DIR "${CMAKE_CURRENT_LIST_DIR}/../tools/ios_app")

# Adds the shared entry point of the iOS apps to a target: see tools/ios_app/ios_app.h
# The target must define 'run_ios_app' in place of 'main'
macro(setup_ios_app _project_name)
	# The entry point is in Objective-C++
	enable_language(OBJCXX)

	set(_ios_app_files "${ACL_IOS_APP_DIR}/ios_app.h" "${ACL_IOS_APP_DIR}/ios_app.mm")
	target_sources(${_project_name} PRIVATE ${_ios_app_files})
	source_group("ios_app" FILES ${_ios_app_files})
	target_include_directories(${_project_name} PRIVATE "${ACL_IOS_APP_DIR}")

	set_property(TARGET ${_project_name} PROPERTY XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC YES)
	set_target_properties(${_project_name} PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${ACL_IOS_APP_DIR}/Info.plist.in")

	target_link_libraries(${_project_name} PRIVATE "-framework UIKit")
endmacro()
