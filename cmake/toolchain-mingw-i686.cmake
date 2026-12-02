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

set(CMAKE_C_COMPILER   ${MA_TOOLS}/bin/i686-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER ${MA_TOOLS}/bin/i686-w64-mingw32-g++)
set(CMAKE_RC_COMPILER  ${MA_TOOLS}/bin/i686-w64-mingw32-windres)
set(CMAKE_AR           ${MA_TOOLS}/bin/i686-w64-mingw32-ar)
set(CMAKE_RANLIB       ${MA_TOOLS}/bin/i686-w64-mingw32-ranlib)
set(CMAKE_LINKER       ${MA_TOOLS}/bin/i686-w64-mingw32-ld)

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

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
