cmake_minimum_required(VERSION 3.20)
project(mobile-net VERSION 0.1.0 LANGUAGES CXX)

option(MOBILENET_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(MOBILENET_WERROR "Treat warnings as errors" OFF)

add_executable(mobile-net src/detect.cpp src/main.cpp src/mbim.cpp src/modem.cpp)
target_compile_features(mobile-net PRIVATE cxx_std_23)
target_compile_options(mobile-net PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections
	$<$<BOOL:${MOBILENET_WERROR}>:-Werror>)
target_link_options(mobile-net PRIVATE -Wl,--gc-sections)
if(MOBILENET_SANITIZE)
	target_compile_options(mobile-net PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(mobile-net PRIVATE -fsanitize=address,undefined)
endif()
install(TARGETS mobile-net RUNTIME DESTINATION sbin)
