# libgamedeck_archive: libarchive (zip, 7z, rar, rar5 readers) behind a thin JNI wrapper.
# Built for the phone as part of native/bcn and, for tests/archive, on its own for a Linux host.
cmake_minimum_required(VERSION 3.22)
project(gamedeck_archive C CXX)

# files of the downloaded sources get the time of unpacking
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)

include(FetchContent)
FetchContent_Declare(xz
    URL https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz
    URL_HASH SHA256=7393bd41ebac79c9817547f27b599a55db5574978f5902453f5a9e6665fec789)
FetchContent_Declare(libarchive
    URL https://github.com/libarchive/libarchive/releases/download/v3.8.12/libarchive-3.8.12.tar.gz
    URL_HASH SHA256=6f7a14d9988277aa115ef9b6c83a4aaae8e0ff0aa5861ed1e743dbd81f4d7454)

# liblzma only, and of it only the decoders
foreach(option XZ_NLS XZ_DOC XZ_TOOL_XZ XZ_TOOL_XZDEC XZ_TOOL_LZMADEC XZ_TOOL_LZMAINFO XZ_TOOL_SCRIPTS
        XZ_LZIP_DECODER XZ_MICROLZMA_ENCODER XZ_MICROLZMA_DECODER)
    set(${option} OFF)
endforeach()
set(XZ_ENCODERS "" CACHE STRING "" FORCE)
FetchContent_GetProperties(xz)
if(NOT xz_POPULATED)
    FetchContent_Populate(xz)
    add_subdirectory(${xz_SOURCE_DIR} ${xz_BINARY_DIR} EXCLUDE_FROM_ALL)
endif()

# Everything optional is off: no crypto library, XML, other compressors, programs or tests.
# liblzma is added by hand below, as libarchive's search cannot find a library that is not built yet.
foreach(option WERROR MBEDTLS NETTLE OPENSSL MD LIBB2 LZ4 LZO LZMA ZSTD BZip2 LIBXML2 BSDXML EXPAT
        WIN32_XMLLITE PCREPOSIX PCRE2POSIX LIBGCC CNG TAR CPIO CAT UNZIP XATTR ACL ICONV TEST INSTALL)
    set(ENABLE_${option} OFF)
endforeach()
set(ENABLE_ZLIB ON)
FetchContent_GetProperties(libarchive)
if(NOT libarchive_POPULATED)
    FetchContent_Populate(libarchive)
    add_subdirectory(${libarchive_SOURCE_DIR} ${libarchive_BINARY_DIR} EXCLUDE_FROM_ALL)
endif()
# config.h leaves these undefined, so they can be set from here
target_compile_definitions(archive_static PRIVATE HAVE_LIBLZMA=1 HAVE_LZMA_H=1)
target_include_directories(archive_static PRIVATE ${xz_SOURCE_DIR}/src/liblzma/api)

add_library(gamedeck_archive SHARED archive_jni.cpp)
target_include_directories(gamedeck_archive PRIVATE ${libarchive_SOURCE_DIR}/libarchive)
if(NOT ANDROID)
    target_include_directories(gamedeck_archive PRIVATE $ENV{JAVA_HOME}/include $ENV{JAVA_HOME}/include/linux)
endif()
target_compile_options(gamedeck_archive PRIVATE -Wall -Wextra)
# z is the system's zlib
target_link_libraries(gamedeck_archive PRIVATE archive_static liblzma z)
target_link_options(gamedeck_archive PRIVATE
    -Wl,--no-undefined -Wl,--exclude-libs,ALL -Wl,--gc-sections -Wl,-z,max-page-size=16384)
