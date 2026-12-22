# Exact-file replacement of libarchive 3.8.8's root CMakeLists.txt for the recipe
# libarchive-3.8.8-v1. It builds one static library with the archive core and the readers
# the arken_fmt_libarchive_v1 capsule opens (RAR 4, RAR 5, CAB, LHA, cpio, ar, ISO 9660):
# no filters, no writers, no disk access, no child processes, no host library probing.
# Upstream's option names are kept; an option this build cannot honour is an error.
cmake_minimum_required(VERSION 3.25)
project(libarchive VERSION 3.8.8 LANGUAGES C)

foreach(_option IN ITEMS BUILD_SHARED_LIBS ENABLE_MBEDTLS ENABLE_NETTLE ENABLE_OPENSSL ENABLE_LIBB2
        ENABLE_LZ4 ENABLE_LZO ENABLE_LZMA ENABLE_ZSTD ENABLE_BZip2 ENABLE_LIBXML2 ENABLE_EXPAT
        ENABLE_PCREPOSIX ENABLE_PCRE2POSIX ENABLE_TAR ENABLE_CPIO ENABLE_CAT ENABLE_UNZIP
        ENABLE_XATTR ENABLE_ACL ENABLE_ICONV ENABLE_TEST ENABLE_INSTALL)
    if(${_option})
        message(FATAL_ERROR "The pinned read-only libarchive build does not support ${_option}")
    endif()
endforeach()
if(NOT ENABLE_ZLIB OR NOT TARGET arken::external_zlib_v1)
    message(FATAL_ERROR "The pinned zlib recipe must be resolved before libarchive")
endif()

configure_file(build/cmake/config.h.in "${CMAKE_CURRENT_BINARY_DIR}/config.h" COPYONLY)

add_library(archive_static STATIC
    libarchive/archive_acl.c
    libarchive/archive_blake2s_ref.c
    libarchive/archive_blake2sp_ref.c
    libarchive/archive_check_magic.c
    libarchive/archive_entry.c
    libarchive/archive_entry_sparse.c
    libarchive/archive_entry_stat.c
    libarchive/archive_entry_strmode.c
    libarchive/archive_entry_xattr.c
    libarchive/archive_ppmd7.c
    libarchive/archive_read.c
    libarchive/archive_read_open_memory.c
    libarchive/archive_read_support_format_ar.c
    libarchive/archive_read_support_format_cab.c
    libarchive/archive_read_support_format_cpio.c
    libarchive/archive_read_support_format_iso9660.c
    libarchive/archive_read_support_format_lha.c
    libarchive/archive_read_support_format_rar.c
    libarchive/archive_read_support_format_rar5.c
    libarchive/archive_string.c
    libarchive/archive_string_sprintf.c
    libarchive/archive_time.c
    libarchive/archive_util.c
    libarchive/archive_virtual.c)
target_compile_features(archive_static PRIVATE c_std_11)
target_compile_definitions(archive_static PRIVATE HAVE_CONFIG_H=1 INTERFACE LIBARCHIVE_STATIC)
target_include_directories(archive_static
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/libarchive>")
target_link_libraries(archive_static PRIVATE "$<BUILD_INTERFACE:arken::external_zlib_v1>")
set_target_properties(archive_static PROPERTIES C_EXTENSIONS ON OUTPUT_NAME archive)
