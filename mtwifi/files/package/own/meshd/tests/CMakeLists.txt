# Tests for the router cannot run where they are built, so they are not asked for
# their names during the build either.
if(CMAKE_CROSSCOMPILING)
	set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
endif()

# mesh_test(name libraries... SOURCES files...)
function(mesh_test name)
	cmake_parse_arguments(ARG "" "" "SOURCES;LIBRARIES" ${ARGN})
	add_executable(${name} ${ARG_SOURCES})
	target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/tests)
	target_link_libraries(${name} PRIVATE ${ARG_LIBRARIES} GTest::gtest_main)
	gtest_discover_tests(${name} DISCOVERY_TIMEOUT 60)
endfunction()
foreach(module wire wsc engine mtwifi)
	add_subdirectory(${module})
endforeach()
add_subdirectory(platform)
