# The phone's cull/edit engine: the desktop's photoCulling Python, ported to C++.
#
# Library versions are the desktop's own pins (resources/django/requirements-*.txt, v5.0.3):
#   OpenCV 4.13.0, Pillow 12.2.0 (its libjpeg-turbo 3.1.4.1 and Little CMS 2.18),
#   rawpy 0.27.0 (its LibRaw 0.22.1, built with zlib, JPEG, LCMS, X3F and RPi support).
# The same sources build for this machine in ../../../../../engine-tests, where every function
# is checked against the desktop's Python.
cmake_minimum_required(VERSION 3.22.1)
project(fpkengine C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Float results must not depend on the compiler fusing a*b+c: the desktop's numpy never does.
add_compile_options(-ffp-contract=off)

# Downloads keep their own timestamps out of the build (newer CMake asks for a choice).
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

include(ExternalProject)
include(FetchContent)

# Sources can come from local folders (FPK_*_SOURCE_DIR) instead of the pinned downloads.
set(FPK_JPEG_SOURCE_DIR "" CACHE PATH "libjpeg-turbo 3.1.4.1 source")
set(FPK_LCMS_SOURCE_DIR "" CACHE PATH "Little CMS 2.18 source")
set(FPK_LIBRAW_SOURCE_DIR "" CACHE PATH "LibRaw 0.22.1 source")

# ---- libjpeg-turbo 3.1.4.1 (commit 9217719d3a58633923b096af4c1d50d304768a64) ----
# Its build refuses add_subdirectory(), so it is built on its own and imported.
set(JPEG_PREFIX ${CMAKE_BINARY_DIR}/jpeg-install)
set(JPEG_LIB ${JPEG_PREFIX}/lib/libjpeg.a)
set(JPEG_ARGS
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX=${JPEG_PREFIX}
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DENABLE_SHARED=OFF
    -DENABLE_STATIC=ON
    -DWITH_TURBOJPEG=OFF
    -DWITH_TOOLS=OFF
    -DWITH_TESTS=OFF
    -DWITH_JAVA=OFF
    # x86 emulators would need NASM for SIMD; without it libjpeg-turbo builds plain C,
    # which gives the same pixels.
    -DREQUIRE_SIMD=OFF
)
if(ANDROID)
    list(APPEND JPEG_ARGS
        -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
        -DANDROID_ABI=${ANDROID_ABI}
        -DANDROID_PLATFORM=${ANDROID_PLATFORM}
        -DANDROID_NDK=${ANDROID_NDK}
        -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}
    )
endif()
if(FPK_JPEG_SOURCE_DIR)
    ExternalProject_Add(jpeg_build
        SOURCE_DIR ${FPK_JPEG_SOURCE_DIR}
        CMAKE_ARGS ${JPEG_ARGS}
        BUILD_BYPRODUCTS ${JPEG_LIB})
else()
    ExternalProject_Add(jpeg_build
        URL https://github.com/libjpeg-turbo/libjpeg-turbo/archive/refs/tags/3.1.4.1.tar.gz
        URL_HASH SHA256=a7da42b640377c2a9a9665e2c4b0ea60cd5599afb48c2521e6df0c9dc9d15a25
        CMAKE_ARGS ${JPEG_ARGS}
        BUILD_BYPRODUCTS ${JPEG_LIB})
endif()
file(MAKE_DIRECTORY ${JPEG_PREFIX}/include)
add_library(fpk_jpeg STATIC IMPORTED GLOBAL)
set_target_properties(fpk_jpeg PROPERTIES
    IMPORTED_LOCATION ${JPEG_LIB}
    INTERFACE_INCLUDE_DIRECTORIES ${JPEG_PREFIX}/include)

# ---- Little CMS 2.18 (commit 35b57af4e1a4d6d7a40ba188f9f4efb7857ff511) ----
if(FPK_LCMS_SOURCE_DIR)
    set(lcms_SOURCE_DIR ${FPK_LCMS_SOURCE_DIR})
else()
    FetchContent_Declare(lcms
        URL https://github.com/mm2/Little-CMS/archive/refs/tags/lcms2.18.tar.gz
        URL_HASH SHA256=4f52a4459a93ac02b88e49b04dc0679e52fc92d36d3b722e5a1a44dbe8118236
        SOURCE_SUBDIR no-cmake-here)
    FetchContent_MakeAvailable(lcms)
endif()
file(GLOB LCMS_SOURCES ${lcms_SOURCE_DIR}/src/*.c)
add_library(fpk_lcms2 STATIC ${LCMS_SOURCES})
target_include_directories(fpk_lcms2 PUBLIC ${lcms_SOURCE_DIR}/include)
target_compile_options(fpk_lcms2 PRIVATE -w)

# ---- LibRaw 0.22.1 (commit b860248a89d9082b8e0a1e202e516f46af9adb29) ----
if(FPK_LIBRAW_SOURCE_DIR)
    set(libraw_SOURCE_DIR ${FPK_LIBRAW_SOURCE_DIR})
else()
    FetchContent_Declare(libraw
        URL https://github.com/LibRaw/LibRaw/archive/refs/tags/0.22.1.tar.gz
        URL_HASH SHA256=e676248284075605aa2697a66eeed7dc258820bd1d4988c724d29edffd726726
        SOURCE_SUBDIR no-cmake-here)
    FetchContent_MakeAvailable(libraw)
endif()
# LIB_OBJECTS of LibRaw's Makefile.dist: every src/**/*.cpp except the three *_ph.cpp stubs.
file(GLOB_RECURSE LIBRAW_SOURCES ${libraw_SOURCE_DIR}/src/*.cpp)
list(FILTER LIBRAW_SOURCES EXCLUDE REGEX "_ph\\.cpp$")
add_library(fpk_libraw STATIC ${LIBRAW_SOURCES})
target_include_directories(fpk_libraw PUBLIC ${libraw_SOURCE_DIR})
target_compile_definitions(fpk_libraw PUBLIC USE_ZLIB USE_JPEG USE_LCMS2 USE_X3FTOOLS USE_6BY9RPI)
target_compile_options(fpk_libraw PRIVATE -w)
find_package(ZLIB REQUIRED)
target_link_libraries(fpk_libraw PUBLIC fpk_jpeg fpk_lcms2 ZLIB::ZLIB)
add_dependencies(fpk_libraw jpeg_build)

# ---- OpenCV 4.13.0 ----
if(ANDROID)
    # From the org.opencv:opencv Maven package (prefab).
    find_package(OpenCV REQUIRED CONFIG)
    set(FPK_OPENCV OpenCV::opencv_java4)
else()
    find_package(OpenCV 4.13 REQUIRED COMPONENTS core imgproc imgcodecs objdetect)
    set(FPK_OPENCV ${OpenCV_LIBS})
endif()

# ---- Pillow 12.2.0 resampling (vendored, HPND licence in third_party/pillow/LICENSE) ----
add_library(fpk_pillow STATIC
    third_party/pillow/Resample.c
    third_party/pillow/Reduce.c
    third_party/pillow/Mode.c
    third_party/pillow/pil_storage_shim.c
    third_party/pillow/pil_bridge.c)
target_include_directories(fpk_pillow PUBLIC third_party/pillow)

# ---- the engine ----
file(GLOB FPK_SOURCES CONFIGURE_DEPENDS
    fpk/imaging/*.cpp fpk/models/*.cpp fpk/faces/*.cpp fpk/culling/*.cpp
    fpk/editing/*.cpp fpk/editing/camera_raw/*.cpp fpk/editing/pending/*.cpp)
add_library(fpk_core STATIC ${FPK_SOURCES})
target_include_directories(fpk_core PUBLIC fpk fpk/imaging fpk/models fpk/faces fpk/culling fpk/editing
    fpk/editing/camera_raw
    # ONNX Runtime 1.22 C API header (MIT); the library itself is the app's onnxruntime-android.
    third_party/onnxruntime
    third_party/pocketfft)
# Our own libjpeg-turbo first, so OpenCV's copy never answers a jpeg_* call of ours.
target_link_libraries(fpk_core PUBLIC fpk_pillow fpk_libraw fpk_jpeg fpk_lcms2 ${FPK_OPENCV})
add_dependencies(fpk_core jpeg_build)
# ONNX Runtime is opened at run time (dlopen), so the engine never bundles a second copy.
target_link_libraries(fpk_core PUBLIC ${CMAKE_DL_LIBS})

if(ANDROID)
    add_library(fpkengine SHARED jni/fpk_jni.cpp)
    target_link_libraries(fpkengine PRIVATE fpk_core log)
    # Symbols resolve inside this library first; nothing of ours is exported but the JNI.
    target_link_options(fpkengine PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,ALL)
endif()
