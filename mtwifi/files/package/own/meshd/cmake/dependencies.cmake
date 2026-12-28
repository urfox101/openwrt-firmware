find_library(MBEDCRYPTO_LIBRARY mbedcrypto)
find_path(MBEDTLS_INCLUDE_DIR mbedtls/dhm.h)
if(MBEDCRYPTO_LIBRARY AND MBEDTLS_INCLUDE_DIR)
	add_library(meshd_crypto INTERFACE)
	target_include_directories(meshd_crypto SYSTEM INTERFACE ${MBEDTLS_INCLUDE_DIR})
	target_link_libraries(meshd_crypto INTERFACE ${MBEDCRYPTO_LIBRARY})
elseif(MESHD_FETCH)
	include(FetchContent)
	set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
	set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
	FetchContent_Declare(mbedtls
		URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
		URL_HASH SHA256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
		EXCLUDE_FROM_ALL SYSTEM)
	FetchContent_MakeAvailable(mbedtls)
	add_library(meshd_crypto INTERFACE)
	target_link_libraries(meshd_crypto INTERFACE mbedcrypto)
else()
	message(FATAL_ERROR "mbedTLS 3.6 not found")
endif()

if(MESHD_TESTS)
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
endif()
