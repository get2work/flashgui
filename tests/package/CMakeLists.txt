cmake_minimum_required(VERSION 3.21)
project(package_consumer LANGUAGES CXX)

find_package(flashgui 1.0 CONFIG REQUIRED PATHS "${package_prefix}" NO_DEFAULT_PATH)

# a second install must not silently replace the first archive
get_target_property(debug_archive flashgui::flashgui IMPORTED_LOCATION_DEBUG)
get_target_property(release_archive flashgui::flashgui IMPORTED_LOCATION_RELEASE)
if(NOT EXISTS "${debug_archive}" OR NOT EXISTS "${release_archive}" OR debug_archive STREQUAL release_archive)
	message(FATAL_ERROR "Expected separate Debug and Release archives: ${debug_archive}, ${release_archive}")
endif()

add_executable(package_consumer main.cpp)
set_target_properties(package_consumer PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_link_libraries(package_consumer PRIVATE flashgui::flashgui)

# release-like archives can all link successfully; check which one CMake selected
if(DEFINED expected_config)
	string(TOUPPER "${expected_config}" expected_config)
	get_target_property(expected_archive flashgui::flashgui IMPORTED_LOCATION_${expected_config})
else()
	set(expected_archive "$<IF:$<CONFIG:Debug>,${debug_archive},${release_archive}>")
	foreach(config IN ITEMS RELWITHDEBINFO MINSIZEREL)
		get_target_property(archive flashgui::flashgui IMPORTED_LOCATION_${config})
		if(archive)
			set(expected_archive "$<IF:$<CONFIG:${config}>,${archive},${expected_archive}>")
		endif()
	endforeach()
endif()
add_custom_command(TARGET package_consumer POST_BUILD
	COMMAND "${CMAKE_COMMAND}" "-Dactual=$<TARGET_FILE:flashgui::flashgui>" "-Dexpected=${expected_archive}"
		-P "${CMAKE_CURRENT_SOURCE_DIR}/check_archive.cmake"
	VERBATIM)
