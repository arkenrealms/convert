/* Arken build configuration for the vendored OpenJPEG 2.5.4 library: the values
 * CMake would substitute into src/lib/openjp2/opj_config_private.h.cmake.in.
 * No host probe: the generic aligned allocator, no large-file stdio; the
 * byte order comes from the compiler. */
#define OPJ_PACKAGE_VERSION "2.5.4"
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define OPJ_BIG_ENDIAN
#endif
