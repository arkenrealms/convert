// Arken adapter (not an upstream file): the pinned skcms in its bounded scalar form,
// compiled once for libjxl under the private names of "skcms.h".
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
#define SKCMS_PORTABLE
#include "skcms.h"
#include <skcms.cc>
#include <src/skcms_TransformBaseline.cc>
