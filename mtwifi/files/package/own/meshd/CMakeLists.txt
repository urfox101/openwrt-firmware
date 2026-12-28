cmake_minimum_required(VERSION 3.20)
project(meshd VERSION 0.1.0 LANGUAGES C CXX)

option(MESHD_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
option(MESHD_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(MESHD_WERROR "Treat warnings as errors" OFF)
option(MESHD_FETCH "Download mbedTLS and GoogleTest when they are not installed" ${PROJECT_IS_TOP_LEVEL})

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(meshd_options INTERFACE)
target_compile_features(meshd_options INTERFACE cxx_std_20)
target_compile_options(meshd_options INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion $<$<BOOL:${MESHD_WERROR}>:-Werror>)
if(NOT MESHD_TESTS)
	target_compile_options(meshd_options INTERFACE -fno-rtti -ffunction-sections -fdata-sections)
	target_link_options(meshd_options INTERFACE -Wl,--gc-sections)
endif()
if(MESHD_SANITIZE)
	target_compile_options(meshd_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(meshd_options INTERFACE -fsanitize=address,undefined)
endif()

include(cmake/dependencies.cmake)

# Each module lists its own sources in src/<module>/CMakeLists.txt. Modules:
#   wire      bytes, TLVs, CMDUs, fragments, LLDP, the 1905 abstraction layer
#   wsc       key exchange that carries the Wi-Fi settings (M1/M2)
#   engine    agent and controller logic, no operating system calls
#   platform  Linux sockets, timers, configuration, control socket (Linux only)
#   mtwifi    MediaTek mt_wifi radio driver access (system calls Linux only)
foreach(module wire wsc engine mtwifi)
	add_subdirectory(src/${module})
endforeach()
# Its portable part is built and tested on every system.
add_subdirectory(src/platform)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_subdirectory(src/app)
endif()

if(MESHD_TESTS)
	enable_testing()
	add_subdirectory(tests)
endif()
