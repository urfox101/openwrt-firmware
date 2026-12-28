cmake_minimum_required(VERSION 3.20)
project(appguard VERSION 0.1.0 LANGUAGES CXX)

option(APPGUARD_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
option(APPGUARD_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(APPGUARD_WERROR "Treat warnings as errors" OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Everything that decides something: no system calls, tested on every system.
add_library(appguard_core STATIC src/flows.cpp src/hello.cpp src/rules.cpp src/usage.cpp)
target_include_directories(appguard_core PUBLIC src)
target_compile_features(appguard_core PUBLIC cxx_std_20)
target_compile_options(appguard_core PUBLIC -Wall -Wextra -Wpedantic -Wshadow -Wconversion $<$<BOOL:${APPGUARD_WERROR}>:-Werror>)
if(NOT APPGUARD_TESTS)
	target_compile_options(appguard_core PUBLIC -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections)
	target_link_options(appguard_core PUBLIC -Wl,--gc-sections)
endif()
if(APPGUARD_SANITIZE)
	target_compile_options(appguard_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(appguard_core PUBLIC -fsanitize=address,undefined)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_executable(appguard src/main.cpp src/queue.cpp)
	target_link_libraries(appguard PRIVATE appguard_core)
	install(TARGETS appguard RUNTIME DESTINATION sbin)
endif()

if(APPGUARD_TESTS)
	enable_testing()
	add_subdirectory(tests)
endif()
