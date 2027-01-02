cmake_minimum_required(VERSION 3.20)
project(ftp-share VERSION 0.1.0 LANGUAGES CXX)

option(FTPSHARE_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(FTPSHARE_WERROR "Treat warnings as errors" OFF)

add_executable(ftp-share src/main.cpp src/session.cpp src/text.cpp)
target_compile_features(ftp-share PRIVATE cxx_std_23)
target_compile_options(ftp-share PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections
	$<$<BOOL:${FTPSHARE_WERROR}>:-Werror>)
target_link_options(ftp-share PRIVATE -Wl,--gc-sections)
# In the C library of OpenWrt, in one of its own elsewhere.
find_library(CRYPT_LIBRARY crypt)
if(CRYPT_LIBRARY)
	target_link_libraries(ftp-share PRIVATE ${CRYPT_LIBRARY})
endif()
if(FTPSHARE_SANITIZE)
	target_compile_options(ftp-share PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
	target_link_options(ftp-share PRIVATE -fsanitize=address,undefined)
endif()
install(TARGETS ftp-share RUNTIME DESTINATION sbin)
