#!/bin/sh
# Static x86 (32-bit) Windows build, compatible with old OSes (Win XP+).
#
# Win XP compatibility notes:
#   * NO -march flag: the previous -march=bonnell tuned for in-order Atoms
#     and lets GCC schedule SSE2 code paths that assume a modern loader;
#     plain -m32 keeps baseline i686 code every x86 Windows can load.
#   * -D_WIN32_WINNT=0x0501 pins the win32 API surface to XP: without it the
#     headers happily emit Vista+ functions and the exe fails to LOAD on XP.
#   * Every object is compiled AND linked from build/static/ — the old script
#     linked build/pool.o (a leftover non-static object) and broke on clean
#     trees.
#   * -Wl,--nxcompat -Wl,--dynamicbase need ASLR support; XP ignores the
#     dynamicbase flag gracefully, so both are kept for hardening on newer
#     Windows.
#   * SDL2 is installed from the official GitHub MinGW zip (2.32.10), not
#     pacman: the MSYS2 mingw32 repository no longer ships mingw-w64-i686-SDL2.
#
# Usage (MSYS2 MinGW32 shell):
#   ./static-build-x86-mingw32.sh
set -e

pacman -S --needed mingw-w64-i686-toolchain unzip
wget -nc https://repo.msys2.org/mingw/mingw32/mingw-w64-i686-glew-2.2.0-3-any.pkg.tar.zst
pacman -U --noconfirm mingw-w64-i686-glew-2.2.0-3-any.pkg.tar.zst

# SDL2 is no longer in the MSYS2 mingw32 repository, so take the official
# MinGW development zip from GitHub and unpack it into the MSYS2 mingw32
# prefix (/mingw32 = C:/msys64/mingw32): headers in include/SDL2, the static
# and import libraries in lib/, and the sdl2-config script in bin/.
SDL2_VERSION=2.32.10
SDL2_ZIP=SDL2-devel-${SDL2_VERSION}-mingw.zip
SDL2_DIR=build/sdl2-devel
wget -nc "https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_VERSION}/${SDL2_ZIP}"
rm -rf "$SDL2_DIR"
mkdir -p "$SDL2_DIR"
unzip -q "$SDL2_ZIP" -d "$SDL2_DIR"
cp -R "$SDL2_DIR/SDL2-${SDL2_VERSION}/i686-w64-mingw32/include/." /mingw32/include/
cp -R "$SDL2_DIR/SDL2-${SDL2_VERSION}/i686-w64-mingw32/lib/." /mingw32/lib/
cp -R "$SDL2_DIR/SDL2-${SDL2_VERSION}/i686-w64-mingw32/bin/." /mingw32/bin/

mkdir -p build/static

# Pack shaders/ and assets/ into the exe (see tools/embed_assets.cxx). The
# generator is a host tool, so it is built without -Dmain=SDL_main.
g++ -std=c++17 -O2 tools/embed_assets.cxx -o build/embed_assets.exe
./build/embed_assets.exe build/embedded_assets windows
g++ -c build/embedded_assets/embedded_assets.S -o build/static/embedded_assets.o

CFLAGS="-Ilib -IC:/msys64/mingw32/include/SDL2 -Dmain=SDL_main -DGLEW_STATIC -D_WIN32_WINNT=0x0501 -std=c++17 -O2 -m32"

g++ $CFLAGS -c src/main.cxx   -o build/static/main.o
g++ $CFLAGS -c src/scene1.cxx -o build/static/scene1.o
g++ $CFLAGS -c src/scene2.cxx -o build/static/scene2.o
g++ $CFLAGS -c src/scene3.cxx -o build/static/scene3.o

g++ -std=c++17 -O2 -m32 \
    -D_WIN32_WINNT=0x0501 \
    -static -static-libgcc -static-libstdc++ \
    build/static/main.o build/static/scene1.o build/static/scene2.o \
    build/static/scene3.o build/static/embedded_assets.o \
    -o build/ElectroBench-static.exe \
    -lmingw32 -mwindows -lSDL2main -lSDL2 -lm \
    -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 \
    -lversion -luuid -ladvapi32 -lsetupapi -lshell32 -ldinput8 \
    -lglew32 -lglu32 -lopengl32 -lSDL2main -lSDL2 -mwindows \
    -Wl,--nxcompat -Wl,--dynamicbase

echo "Built build/ElectroBench-static.exe (Win XP+ compatible)"
