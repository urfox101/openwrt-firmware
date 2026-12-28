cmake_minimum_required(VERSION 3.20)
project(wan-detect VERSION 0.1.0 LANGUAGES CXX)

option(WANDETECT_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
option(WANDETECT_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(WANDETECT_WERROR "Treat warnings as errors" OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Everything that decides something: no system calls, tested on every system.
add_library(wandetect_core STATIC src/frames.cpp src/json.cpp src/survey.cpp src/uci.cpp src/watcher.cpp)
target_include_directories(wandetect_core PUBLIC src)
target_compile_features(wandetect_core PUBLIC cxx_std_23)
target_compile_options(wandetect_core PUBLIC -Wall -Wextra -Wpedantic -Wshadow -Wconversion $<$<BOOL:${WANDETECT_WERROR}>:-Werror>)
if(NOT WANDETECT_TESTS)
	target_compile_options(wandetect_core PUBLIC -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections)
	target_link_options(wandetect_core PUBLIC -Wl,--gc-sections)
endif()
if(WANDETECT_SANITIZE)
	target_compile_options(wandetect_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(wandetect_core PUBLIC -fsanitize=address,undefined)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_executable(wan-detect src/config.cpp src/daemon.cpp src/links.cpp src/main.cpp src/prober.cpp src/process.cpp src/runtime.cpp)
	target_link_libraries(wan-detect PRIVATE wandetect_core)
	install(TARGETS wan-detect RUNTIME DESTINATION sbin)
endif()

if(WANDETECT_TESTS)
	enable_testing()
	add_subdirectory(tests)
endif()
