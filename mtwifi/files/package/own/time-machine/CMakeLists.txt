cmake_minimum_required(VERSION 3.20)
project(time-machine VERSION 0.1.0 LANGUAGES CXX)

option(TIMEMACHINE_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(TIMEMACHINE_WERROR "Treat warnings as errors" OFF)

add_executable(time-machine src/dns.cpp src/main.cpp src/responder.cpp)
target_compile_features(time-machine PRIVATE cxx_std_23)
target_compile_options(time-machine PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections
	$<$<BOOL:${TIMEMACHINE_WERROR}>:-Werror>)
target_link_options(time-machine PRIVATE -Wl,--gc-sections)
if(TIMEMACHINE_SANITIZE)
	target_compile_options(time-machine PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(time-machine PRIVATE -fsanitize=address,undefined)
endif()
install(TARGETS time-machine RUNTIME DESTINATION sbin)
