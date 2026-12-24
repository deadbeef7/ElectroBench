#!/bin/sh
# Builds a self-contained portable Windows ZIP of ElectroBench (MSYS2).
#
# Shaders and assets are embedded in the executable (tools/embed_assets.cxx),
# so the ZIP only needs ElectroBench.exe and the MinGW DLLs beside it. Windows
# system DLLs (KERNEL32, OPENGL32, ...) are not copied; they come from the host.
#
# Usage (MSYS2 MINGW64/MINGW32 shell): ./packaging/build-windows.sh
#   SKIP_BUILD=1 skips `make` and packages the existing build/ElectroBench.exe.
#   STATIC=1 uses `make STATIC=1` -> build/ElectroBench-static.exe (no DLLs).
# Output: dist/ElectroBench-windows-<arch>.zip  (x64 or x86)
set -e

cd "$(dirname "$0")/.."

case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) ;;
  *) echo "build-windows: run this script in an MSYS2 MinGW shell" >&2; exit 1 ;;
esac

if ! command -v zip >/dev/null 2>&1; then
  echo "build-windows: 'zip' is needed (pacman -S zip)" >&2
  exit 1
fi

STATIC="${STATIC:-0}"
if [ "${SKIP_BUILD:-0}" != "1" ]; then
  make STATIC="$STATIC"
fi

if [ "$STATIC" = "1" ]; then
  BIN="build/ElectroBench-static.exe"
else
  BIN="build/ElectroBench.exe"
fi
if [ ! -f "$BIN" ]; then
  echo "build-windows: missing $BIN (run make first)" >&2
  exit 1
fi

# Same bitness as the shell/toolchain: MINGW64 -> x64, MINGW32 -> x86.
case "$(uname -m)" in
  x86_64|amd64) ARCH=x64 ;;
  i686|i386)    ARCH=x86 ;;
  *)            ARCH="$(uname -m)" ;;
esac

OUT_DIR="dist/ElectroBench-windows-$ARCH"
rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR"
cp "$BIN" "$OUT_DIR/ElectroBench.exe"

# Bundle every DLL that lives in the MSYS2 MinGW prefix (the exe, and in turn
# the DLLs it pulls in). Anything under /c/WINDOWS or similar is left alone.
if [ "$STATIC" != "1" ]; then
  PENDING="dist/.winlibs.pending"
  WORK="dist/.winlibs.work"
  : > "$PENDING"
  add_dlls() {
    ldd "$1" 2>/dev/null | awk '/=> \// {print $3} /^[ \t]+\// {print $1}' | while IFS= read -r dll; do
      case "$dll" in
        /mingw*/*|/ucrt*/*|/clang*/*) ;;
        *) continue ;;
      esac
      [ -f "$dll" ] || continue
      base="$(basename "$dll")"
      if [ ! -f "$OUT_DIR/$base" ]; then
        cp -L "$dll" "$OUT_DIR/$base"
        echo "$OUT_DIR/$base" >> "$PENDING"
      fi
    done
  }
  add_dlls "$BIN"
  while [ -s "$PENDING" ]; do
    cp "$PENDING" "$WORK"
    : > "$PENDING"
    while IFS= read -r dll; do
      add_dlls "$dll"
    done < "$WORK"
  done
  rm -f "$PENDING" "$WORK"
fi

cp LICENSE "$OUT_DIR/LICENSE.txt"

ZIP="dist/ElectroBench-windows-$ARCH.zip"
rm -f "$ZIP"
(cd "$OUT_DIR" && zip -qr "../$(basename "$ZIP")" .)
echo "build-windows: wrote $ZIP"
