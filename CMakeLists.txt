cmake_minimum_required(VERSION 3.20)
project(ma C CXX)

# ---------------------------------------------------------------------------
# This builds the Metal Arms Windows target with mingw-w64. The source lists are in
# cmake/sources_*.cmake. The Visual Studio .NET 2003 projects are not in the repo.
#
#   cmake -S . -B ../build -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake
#   cmake --build ../build -j8
#
# The toolchain file takes the compilers from MA_TOOLS (-DMA_TOOLS=<folder> or
# the environment variable). The default is /workspaces/ma/tools, the path in
# the original build container, where `. /workspaces/ma/tools/env.sh` set up
# the shell. tools/check_windows_build.sh runs this build with the Homebrew
# mingw-w64 on a Mac.
# ---------------------------------------------------------------------------

# The game is /MACHINE:I386 and assumes 32-bit long, 4-byte pointers and
# PowerPC-flavoured alignment. A 64-bit target would introduce silent type bugs,
# so refuse it outright rather than let it look like it works.
#
# The macOS build is the one exception. It is arm64 only, keeps every structure
# that comes from the disc data at its 32-bit layout, and builds the target
# "metalarms" (see ./build.sh and the README section "Run it on macOS").
if(APPLE)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
    message(FATAL_ERROR "The macOS build of ma is arm64 only; got ${CMAKE_SYSTEM_PROCESSOR}.")
  endif()
  set(MA_MACOS ON)
elseif(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR
    "ma must be built 32-bit (i686-w64-mingw32); got ${CMAKE_SIZEOF_VOID_P}-byte pointers. "
    "Configure with -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake")
endif()

# _FANGDEF_WINGC selects GameCube alignment and disables the SSE paths in
# fmath_vec/fangalign. The original Visual Studio projects were inconsistent: the
# GCDebug and GCRelease configurations of fang2win were built WITH it while no
# configuration of ma_win had it, which is an ABI hazard since those macros
# change struct layout. Keep one
# setting across every target here; default off matches retail semantics.
option(MA_WINGC "GameCube alignment, no SSE (must match across all targets)" OFF)
if(MA_MACOS)
  # arm64 has no SSE, and the Windows port ships with this configuration too.
  set(MA_WINGC ON CACHE BOOL "GameCube alignment, no SSE (must match across all targets)" FORCE)
endif()

# Bink video backend.  "internal" (the shipping default since R149) compiles
# the portable decoder in Lib/Bink/internal into ma_win and removes the
# binkw32.lib import.  "external" keeps the retail/FFmpeg binkw32.dll drop-in
# as a fallback build.
set(MA_BINK_BACKEND "internal" CACHE STRING "Bink backend: internal or external")
set_property(CACHE MA_BINK_BACKEND PROPERTY STRINGS external internal)
if(NOT MA_BINK_BACKEND MATCHES "^(external|internal)$")
  message(FATAL_ERROR "MA_BINK_BACKEND must be external or internal, got '${MA_BINK_BACKEND}'")
endif()

# The MFC debug shell is excluded (see cmake/sources_ma_win.cmake). Without this the
# build still tries to link the asset browser and vidmode picker.
option(MA_BUILD_SHELL "Build the MFC debug shell (requires MSVC; mingw cannot)" OFF)

if(MA_BUILD_SHELL)
  message(FATAL_ERROR "MA_BUILD_SHELL requires MFC and is not supported by this toolchain")
endif()

# C++11 is required, not cosmetic: the engine's vector/quaternion types are
# type-punning unions whose members have non-trivial constructors (e.g.
# CFVec4A inside CFVec3A). GCC only accepts those from -std=c++11 onward
# ("unrestricted unions"); in C++98 mode every use is a hard error. The
# SmallAMX interpreter also relies on computed goto, hence the GNU extensions.
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)          # gnu++11: computed gotos, anonymous structs
set(CMAKE_C_STANDARD 99)

if(MA_MACOS)
  add_compile_options(
    -fms-extensions                   # __declspec, __int64 and pointer-to-u32 casts
    -fshort-wchar                     # wchar_t is 16 bits wide in the game data
    -fno-strict-aliasing
    -fwrapv
    -ffp-contract=off                 # no fused multiply-add: keep the x86 float results
    -fno-delete-null-pointer-checks
    -Wno-everything
    -Werror=class-varargs             # a 4-byte FPTR32 field given to a printf function, which reads 8 bytes
    # malloc and its relatives must allocate where 32-bit values can point (see the header).
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/compat/macos/ma_window.h"
  )
else()
  add_compile_options(-fpermissive)   # 2003 MSVC code; downgrade what we can
  # The code was written for MSVC, which has no strict aliasing rule, and it uses values through pointers
  # of another type in many places. -Wstrict-aliasing=2 lists them, but only without this flag. One such
  # write crashed the exe that GCC 16 builds at -O2 or -O3 while the first world loads. It is fixed in
  # fworld_CreateGameObjects, and WEDMmines01 loads without this flag, but no GCC 16 exe without it was
  # tested beyond that level.
  add_compile_options(-fno-strict-aliasing)
endif()
add_compile_options(
  -Wno-deprecated-declarations
  -Wno-unused-variable
  -Wno-unused-but-set-variable
  -Wno-unused-function
  -Wno-unknown-pragmas
  -Wno-write-strings
  -Wno-invalid-offsetof
  -Wno-pointer-to-int-cast
  -Wno-int-to-pointer-cast
  -Wno-long-long
)

# Link the MinGW runtime statically. Otherwise ma_win.exe imports
# libgcc_s_dw2-1.dll and libstdc++-6.dll, which then have to be shipped next to
# it -- Wine reported exactly that as a load failure. -static-libgcc and
# -static-libstdc++ remove those two, and -static also folds in winpthread, so
# the executable is self-contained.
if (MINGW)
  # -static rather than the individual -static-lib* flags: CMake reorders the
  # libraries after them, which left libwinpthread-1.dll still imported.
  add_link_options(-static)
endif()

include(cmake/sources_smallamx.cmake)
include(cmake/sources_fang2win.cmake)
include(cmake/sources_ma_win.cmake)

# Definitions shared by every target. Kept uniform so the game and the engine
# library cannot disagree about struct layout.
if(NOT MA_MACOS)
  add_compile_definitions(_WINDOWS)
endif()
add_compile_definitions(
  WIN32
  _FANGDEF_PLATFORM_WIN
  $<$<CONFIG:Debug>:_DEBUG>
  $<$<CONFIG:Release>:NDEBUG>
  _FANGDEF_ENABLE_DEV_FEATURES
)
if(MA_WINGC)
  add_compile_definitions(_FANGDEF_WINGC)
endif()

# Optional banner tag for one-off configurations, e.g. -DMA_BUILD_TAG=" (O2)".
# It only affects the "[ma] port build" line, so a test exe can be told apart
# from the ordinary build of the same round without changing the round itself.
if(MA_BUILD_TAG)
  add_compile_definitions("MA_PORT_BUILD_TAG=\"${MA_BUILD_TAG}\"")
endif()

# ---------------------------------------------------------------------------
# SmallAMX -- the scripting VM (Pawn-like) the game logic is scripted against.
# Third-party C, needs <stdint.h> types that used to arrive transitively.
# ---------------------------------------------------------------------------
add_library(smallamx STATIC ${SMALLAMX_SOURCES})
target_include_directories(smallamx PUBLIC Lib/SmallAMX)
target_compile_definitions(smallamx PRIVATE AMX_NODYNAL)
target_compile_options(smallamx PRIVATE -include stdint.h)

# ---------------------------------------------------------------------------
# Fang2 -- engine core plus the D3D8 renderer.
# ---------------------------------------------------------------------------
# compat/mfc.cpp implements the CWinThread subset fdx8loop.cpp uses. It is
# listed here rather than in cmake/sources_fang2win.cmake because it is not an
# engine file.
# compat/d3dx8_compat.cpp supplies the D3DX8 entry points mingw does not have
# (D3DXLoadSurfaceFromMemory, D3DXCreateCubeTexture).
#
# The macOS build keeps the D3D8 renderer and runs it on DXVK native (built by
# tools/macos_dxvk.sh). The pad module and the Win32 and DirectSound functions
# have macOS implementations on SDL3.
if(MA_MACOS)
  list(REMOVE_ITEM FANG2WIN_SOURCES
    Lib/Fang2/dx/fdx8padio.cpp        # DirectInput
  )
  set(MA_PLATFORM_SOURCES
    Lib/Fang2/macos/fmacpadio.cpp
    compat/macos/win32_shim.cpp
    compat/macos/user32_sdl.cpp
    compat/macos/wide_shim.cpp
    compat/macos/dsound_sdl.cpp
    compat/mfc.cpp                    # CString only
  )
  set(MA_DXVK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/deps/dxvk-install" CACHE PATH
    "Install folder of the patched DXVK native (tools/macos_dxvk.sh)")
  find_library(MA_DXVK_D3D8 dxvk_d3d8 PATHS "${MA_DXVK_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
  find_package(SDL3 REQUIRED CONFIG)
else()
  set(MA_PLATFORM_SOURCES compat/mfc.cpp)
endif()
add_library(fang2win STATIC ${FANG2WIN_SOURCES}
  ${MA_PLATFORM_SOURCES}
  compat/d3dx8_compat.cpp
  Lib/Fang2/pc_mods.cpp
)
if(MA_MACOS)
  # compat/macos comes first: its windows.h adds to the DXVK one with #include_next.
  target_include_directories(fang2win PUBLIC compat/macos "${MA_DXVK_ROOT}/include/dxvk")
  target_include_directories(smallamx PUBLIC compat/macos)
endif()
target_include_directories(fang2win PUBLIC
  Lib/Fang2
  Lib/Fang2/dx
  Lib/SmallAMX
  Lib/Bink
  compat
)
target_include_directories(fang2win PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(MA_MACOS)
  target_link_libraries(fang2win PUBLIC smallamx SDL3::SDL3 "${MA_DXVK_D3D8}")
else()
  target_link_libraries(fang2win PUBLIC
    smallamx
    d3d8                # renderer device
    dinput8             # pad
    dsound              # sound
    winmm               # timers
    dxguid
    uuid
    gdi32
    ole32
  )
endif()

# ---------------------------------------------------------------------------
# In-tree Bink backend (optional).
# ---------------------------------------------------------------------------
# The decoder and the 14-function ABI are built into a static library.  The
# game and fang2win must see __RADINEXE__ so bink.h declares the functions as
# plain static symbols instead of dllimport; the internal library defines it
# for its own translation unit as well.
if(MA_BINK_BACKEND STREQUAL "internal")
  add_library(bink_internal STATIC
    Lib/Bink/internal/bink_audio.cpp
    Lib/Bink/internal/bink_dct.cpp
    Lib/Bink/internal/bink_decoder.cpp
    Lib/Bink/internal/bink_idct.cpp
    Lib/Bink/internal/bink_tables.cpp
    Lib/Bink/internal/bink_video.cpp
    Lib/Bink/internal/bink_internal_abi.cpp
  )
  target_include_directories(bink_internal PUBLIC
    Lib/Bink
    Lib/Bink/internal
  )
  target_compile_definitions(bink_internal PRIVATE __RADINEXE__)
  # Malformed/mod movie bitstreams can push the integer IDCT outside the
  # mathematical range.  Signed wrap keeps that defined; retail files are
  # unaffected and validation against FFmpeg is unchanged.
  target_compile_options(bink_internal PRIVATE -fwrapv)
  if(MA_MACOS)
    target_link_libraries(bink_internal PUBLIC fang2win)
  else()
    target_link_libraries(bink_internal PUBLIC d3d8 dsound)
  endif()
  target_compile_definitions(fang2win PUBLIC __RADINEXE__)
endif()

# ---------------------------------------------------------------------------
# Pad checks: the program of tools/pad_check.sh and the stand-in dinput8.dll of tools/check_pads.py.
# ---------------------------------------------------------------------------
# The DLL gets a folder of its own, because an exe loads the dinput8.dll that lies next to it.
# pad_check.cpp replaces two functions of fdx8vid.cpp, and the linker takes the first definition.
if(NOT MA_MACOS AND TARGET bink_internal)
  add_executable(pad_check EXCLUDE_FROM_ALL tools/pad_check.cpp)
  target_link_libraries(pad_check PRIVATE fang2win bink_internal)
  target_link_options(pad_check PRIVATE -Wl,--allow-multiple-definition)
  add_library(pad_standin SHARED EXCLUDE_FROM_ALL tools/pad_standin.cpp)
  target_link_libraries(pad_standin PRIVATE dxguid)
  target_link_options(pad_standin PRIVATE -Wl,--kill-at)
  set_target_properties(pad_standin PROPERTIES PREFIX "" OUTPUT_NAME dinput8
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pad-standin")
endif()

# ---------------------------------------------------------------------------
# ma_win -- the game.
# ---------------------------------------------------------------------------
# App/ma/win/main_win.cpp is not an original game file: the retail PC build
# got its entry point from MFC (CMa_winApp in App/ma/win/ma_win.cpp, excluded
# below as it needs real MFC). main_win.cpp supplies a plain WinMain that runs
# the same fang_Init/Fang_ConfigDefs/fang_Startup/gameloop_Start sequence.
#
# The macOS executable is "metalarms". It uses main_win.cpp too, without the launch dialog
# and the disc extraction. compat/macos/ma_window.cpp is part of the executable because it
# replaces operator new and delete for the program. Those operators are not exported, so
# that DXVK and the system libraries keep their own.
if(MA_MACOS)
  set(MA_EXE metalarms)
  add_executable(metalarms ${MA_WIN_SOURCES}
    App/ma/win/main_win.cpp
    compat/macos/ma_window.cpp
  )
  target_link_options(metalarms PRIVATE
    "LINKER:-unexported_symbol,__Zn[wa]*"
    "LINKER:-unexported_symbol,__Zd[la]*")
  set_target_properties(metalarms PROPERTIES
    BUILD_RPATH "${MA_DXVK_ROOT}/lib;/opt/homebrew/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
else()
  set(MA_EXE ma_win)
  add_executable(ma_win
    ${MA_WIN_SOURCES}
    App/ma/win/main_win.cpp
    App/ma/win/xiso_extract.cpp
  )
endif()
set(MA_BRIDGE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/XboxXBERecomp/runtime/bridge)
if(NOT EXISTS ${MA_BRIDGE_DIR}/CMakeLists.txt)
  message(FATAL_ERROR "The bridge submodule is empty: run git submodule update --init")
endif()
add_subdirectory(${MA_BRIDGE_DIR} bridge)
target_link_libraries(${MA_EXE} PRIVATE recomp_bridge)

target_include_directories(${MA_EXE} PRIVATE
  App/ma
  App/ma/win
  App/ma/Ai
  Lib/Fang2
  Lib/Fang2/dx
  Lib/SmallAMX
  Lib/Bink
  compat
)
if(MA_BINK_BACKEND STREQUAL "internal")
  target_compile_definitions(${MA_EXE} PRIVATE __RADINEXE__)
  target_link_libraries(${MA_EXE} PRIVATE
    fang2win
    bink_internal
  )
else()
  target_link_libraries(${MA_EXE} PRIVATE
    fang2win
    ${CMAKE_CURRENT_SOURCE_DIR}/Lib/Bink/binkw32.lib   # Bink video (App/ma/win/binkw32.dll)
  )
endif()
