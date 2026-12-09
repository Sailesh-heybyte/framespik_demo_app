# Host build of the phone's native engine, for checking it against the desktop's Python.
#
# It builds the app's own native CMake (android/fpkengine/src/main/cpp) for this machine, so
# the tests and the phone share sources, library versions and compile options.
#
#   cmake -S engine-tests -B build/engine-tests -DOpenCV_DIR=<OpenCV 4.13.0 built without IPP>
#         [-DFPK_JPEG_SOURCE_DIR=... -DFPK_LCMS_SOURCE_DIR=... -DFPK_LIBRAW_SOURCE_DIR=...]
#   cmake --build build/engine-tests
#   python engine-tests/compare_imaging.py --desktop <desktop v5.0.3>/resources/django --probe build/engine-tests/fpk_probe
cmake_minimum_required(VERSION 3.22)
project(fpk_engine_tests C CXX)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../android/fpkengine/src/main/cpp ${CMAKE_BINARY_DIR}/engine)

file(GLOB FPK_PROBE_SOURCES CONFIGURE_DEPENDS probes/*.cpp)
add_executable(fpk_probe probe.cpp ${FPK_PROBE_SOURCES})
target_include_directories(fpk_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fpk_probe PRIVATE fpk_core)
