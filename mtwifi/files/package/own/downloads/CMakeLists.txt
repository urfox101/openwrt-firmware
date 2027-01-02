cmake_minimum_required(VERSION 3.20)
project(downloads VERSION 0.1.0 LANGUAGES CXX)

option(DOWNLOADS_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(DOWNLOADS_WERROR "Treat warnings as errors" OFF)

add_executable(downloads src/bencode.cpp src/bt.cpp src/control.cpp src/main.cpp src/manager.cpp src/sha1.cpp src/storage.cpp src/system.cpp src/torrent.cpp src/tracker.cpp src/url.cpp src/wire.cpp)
target_compile_features(downloads PRIVATE cxx_std_23)
target_compile_options(downloads PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections
	$<$<BOOL:${DOWNLOADS_WERROR}>:-Werror>)
target_link_options(downloads PRIVATE -Wl,--gc-sections)
if(DOWNLOADS_SANITIZE)
	target_compile_options(downloads PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(downloads PRIVATE -fsanitize=address,undefined)
endif()
install(TARGETS downloads RUNTIME DESTINATION sbin)
