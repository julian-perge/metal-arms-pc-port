set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)

# MA_TOOLS is the folder that holds bin/i686-w64-mingw32-gcc. Set it with
# -DMA_TOOLS=<folder> or with the MA_TOOLS environment variable. The default is
# the path inside the container that the port was first built in.
if(NOT MA_TOOLS)
  if(DEFINED ENV{MA_TOOLS} AND NOT "$ENV{MA_TOOLS}" STREQUAL "")
    set(MA_TOOLS "$ENV{MA_TOOLS}")
  else()
    set(MA_TOOLS /workspaces/ma/tools)
  endif()
endif()
set(MA_TOOLS "${MA_TOOLS}" CACHE PATH "Folder that holds bin/i686-w64-mingw32-gcc")
# CMake runs this file again inside each compiler test project. Without this
# line a -DMA_TOOLS value would not reach those projects.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MA_TOOLS)

# A CMake that runs on Windows needs the .exe suffix in a full tool path.
# MSYS2 mingw32 (C:/msys64/mingw32) has prefixed names only for gcc and g++.
# Its binutils have plain names only, so use the plain name when the prefixed
# one is missing. Homebrew and the container keep the prefixed names.
if(CMAKE_HOST_WIN32)
  set(_ma_exe .exe)
else()
  set(_ma_exe "")
endif()
foreach(_ma_tool gcc g++ windres ar ranlib ld)
  set(_ma_prefixed ${MA_TOOLS}/bin/i686-w64-mingw32-${_ma_tool}${_ma_exe})
  set(_ma_plain ${MA_TOOLS}/bin/${_ma_tool}${_ma_exe})
  if(NOT EXISTS ${_ma_prefixed} AND EXISTS ${_ma_plain})
    set(_ma_${_ma_tool} ${_ma_plain})
  else()
    set(_ma_${_ma_tool} ${_ma_prefixed})
  endif()
endforeach()

set(CMAKE_C_COMPILER   ${_ma_gcc})
set(CMAKE_CXX_COMPILER ${_ma_g++})
set(CMAKE_RC_COMPILER  ${_ma_windres})
set(CMAKE_AR           ${_ma_ar})
set(CMAKE_RANLIB       ${_ma_ranlib})
set(CMAKE_LINKER       ${_ma_ld})

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# GCC cannot compile the MSVC __asm blocks of the default MA_WINGC=OFF path, so
# the README command failed with "missing terminating ' character" in
# fdx8math_quat.inl. The shipped builds and tools/check_windows_build.sh use
# MA_WINGC=ON. This sets that as the default; a -DMA_WINGC value still wins.
set(MA_WINGC ON CACHE BOOL "GameCube alignment, no SSE (must match across all targets)")

if(EXISTS ${MA_TOOLS}/i686-w64-mingw32)
  set(CMAKE_FIND_ROOT_PATH ${MA_TOOLS}/i686-w64-mingw32)
elseif(EXISTS ${MA_TOOLS}/x86_64-w64-mingw32/i686-w64-mingw32)
  set(CMAKE_FIND_ROOT_PATH ${MA_TOOLS}/x86_64-w64-mingw32/i686-w64-mingw32)
else()
  set(CMAKE_FIND_ROOT_PATH ${MA_TOOLS})
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# SSE/SSE2 are baseline for any x86-64-era CPU and are already assumed by the
# original MSVC build (it used __m128 in CFVec4A and the XMM intrinsics). Enable
# them explicitly: GCC otherwise targets generic i686, where _mm_* intrinsics
# are always_inline and fail with "target specific option mismatch".
add_compile_options(-m32 -msse -msse2)
add_link_options(-m32)
