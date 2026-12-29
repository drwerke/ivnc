# SPDX-License-Identifier: GPL-3.0-or-later
# CMake toolchain file for the libjpeg-turbo build. TC (the Theos toolchain
# folder) and IVNC_CFLAGS come from the Makefile through the environment.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_SIZEOF_VOID_P 4)
set(CMAKE_C_COMPILER "$ENV{TC}/linux/iphone/bin/clang")
set(CMAKE_C_FLAGS_INIT "$ENV{IVNC_CFLAGS}")
set(CMAKE_AR "$ENV{TC}/linux/iphone/bin/ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "$ENV{TC}/linux/iphone/bin/ranlib" CACHE FILEPATH "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# the cctools ar cannot run ranlib by itself
set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> rcS <TARGET> <OBJECTS>")
set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> rS <TARGET> <OBJECTS>")
set(CMAKE_C_ARCHIVE_FINISH "<CMAKE_RANLIB> <TARGET>")
