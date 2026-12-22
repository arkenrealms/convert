// Arken configuration of libjxl 0.11.2 (not an upstream file; upstream generates it with CMake).
#ifndef JXL_EXPORT_H
#define JXL_EXPORT_H
// Static library only: nothing is exported.
#define JXL_EXPORT
#define JXL_NO_EXPORT
#define JXL_DEPRECATED __attribute__((__deprecated__))
#endif
