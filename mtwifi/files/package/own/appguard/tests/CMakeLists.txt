find_package(GTest QUIET)
if(NOT GTest_FOUND)
	include(FetchContent)
	FetchContent_Declare(googletest
		URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
		URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
		EXCLUDE_FROM_ALL SYSTEM)
	set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
	FetchContent_MakeAvailable(googletest)
	if(NOT TARGET GTest::gtest_main)
		add_library(GTest::gtest_main ALIAS gtest_main)
	endif()
endif()
include(GoogleTest)
if(CMAKE_CROSSCOMPILING)
	set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
endif()

add_executable(test_appguard test_flows.cpp test_hello.cpp test_rules.cpp)
target_link_libraries(test_appguard PRIVATE appguard_core GTest::gtest_main)
gtest_discover_tests(test_appguard DISCOVERY_TIMEOUT 60)
