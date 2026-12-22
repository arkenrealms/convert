cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID l10n
    SOURCES src/text.cpp src/xml.cpp src/po.cpp src/mo.cpp src/xliff.cpp src/resx.cpp src/strings.cpp
        src/android.cpp src/arb.cpp src/register.cpp
    TESTS tests/l10n_tests.cpp)
