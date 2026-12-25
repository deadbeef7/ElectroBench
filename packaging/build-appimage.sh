#!/bin/sh
# Builds a self-contained Linux x86_64 AppImage of ElectroBench.
#
# Shaders and assets are embedded in the executable (tools/embed_assets.cxx),
# so the AppDir only needs the binary, its shared-library dependencies, AppRun,
# the .desktop file and the icon.
#
# Usage: ./packaging/build-appimage.sh    (or: make appimage)
#   SKIP_BUILD=1 skips the `make` step and packages build/ElectroBench.
#   If SDL2/GLEW are not installed system-wide, point LD_LIBRARY_PATH at them
#   while running this script so ldd can resolve and bundle them.
# Output: dist/ElectroBench-<arch>.AppImage
set -e

cd "$(dirname "$0")/.."
ROOT="$(pwd)"

if [ "${SKIP_BUILD:-0}" != "1" ]; then
  make
fi

BIN="$ROOT/build/ElectroBench"
if [ ! -x "$BIN" ]; then
  echo "build-appimage: missing $BIN (run make first)" >&2
  exit 1
fi

OUT_DIR="$ROOT/dist"
APPDIR="$OUT_DIR/ElectroBench.AppDir"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" \
         "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/icons/hicolor/256x256/apps" \
         "$APPDIR/usr/share/icons/hicolor/scalable/apps"

cp "$BIN" "$APPDIR/usr/bin/ElectroBench"
cp packaging/electrobench.desktop "$APPDIR/electrobench.desktop"
cp packaging/electrobench.desktop "$APPDIR/usr/share/applications/electrobench.desktop"
# .DirIcon must be a PNG; appimagetool rejects an SVG here.
cp packaging/electrobench.png "$APPDIR/electrobench.png"
cp packaging/electrobench.png "$APPDIR/.DirIcon"
cp packaging/electrobench.png "$APPDIR/usr/share/icons/hicolor/256x256/apps/electrobench.png"
cp packaging/electrobench.svg "$APPDIR/electrobench.svg"
cp packaging/electrobench.svg "$APPDIR/usr/share/icons/hicolor/scalable/apps/electrobench.svg"

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib:${LD_LIBRARY_PATH:-}"
exec "$HERE/usr/bin/ElectroBench" "$@"
EOF
chmod +x "$APPDIR/AppRun"

# Libraries that must come from the host: glibc and the graphics driver stack.
EXCLUDE='^(ld-linux.*|libc\.so.*|libm\.so.*|libmvec\.so.*|libdl\.so.*|libpthread\.so.*|librt\.so.*|libresolv\.so.*|libnsl\.so.*|libutil\.so.*|libanl\.so.*|libBrokenLocale\.so.*|libnss_.*|libthread_db\.so.*|libGL\.so.*|libGLX\.so.*|libEGL\.so.*|libOpenGL\.so.*|libGLdispatch\.so.*|libGLU\.so.*|libglapi\.so.*|libdrm\.so.*|libgbm\.so.*)$'

PENDING="$OUT_DIR/.libs.pending"
WORK="$OUT_DIR/.libs.work"
: > "$PENDING"

add_libs() {
  LD_LIBRARY_PATH="$APPDIR/usr/lib:${LD_LIBRARY_PATH:-}" ldd "$1" 2>/dev/null |
    awk '/=> \// {print $3} /^\t\/[^ ]* \(0x/ {print $1}' |
    while read -r lib; do
      [ -f "$lib" ] || continue
      base="$(basename "$lib")"
      if echo "$base" | grep -Eq "$EXCLUDE"; then continue; fi
      if [ ! -f "$APPDIR/usr/lib/$base" ]; then
        cp -L "$lib" "$APPDIR/usr/lib/$base"
        echo "$APPDIR/usr/lib/$base" >> "$PENDING"
      fi
    done
}

add_libs "$BIN"
while [ -s "$PENDING" ]; do
  cp "$PENDING" "$WORK"
  : > "$PENDING"
  while IFS= read -r lib; do
    add_libs "$lib"
  done < "$WORK"
done
rm -f "$PENDING" "$WORK"

ARCH="$(uname -m)"
case "$ARCH" in
  x86_64|amd64|i?86) TOOL_ARCH=x86_64 ;;
  aarch64|arm64) TOOL_ARCH=aarch64 ;;
  *) TOOL_ARCH="$ARCH" ;;
esac

CACHE="${XDG_CACHE_HOME:-$HOME/.cache}/electrobench"
TOOL="${APPIMAGETOOL:-}"
if [ -z "$TOOL" ]; then
  if command -v appimagetool >/dev/null 2>&1; then
    TOOL="$(command -v appimagetool)"
  elif [ -x "$CACHE/appimagetool-$TOOL_ARCH.AppImage" ]; then
    TOOL="$CACHE/appimagetool-$TOOL_ARCH.AppImage"
  else
    mkdir -p "$CACHE"
    URL="https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-$TOOL_ARCH.AppImage"
    echo "build-appimage: downloading appimagetool..."
    if command -v curl >/dev/null 2>&1; then
      curl -fsSL -o "$CACHE/appimagetool-$TOOL_ARCH.AppImage" "$URL"
    else
      wget -qO "$CACHE/appimagetool-$TOOL_ARCH.AppImage" "$URL"
    fi
    chmod +x "$CACHE/appimagetool-$TOOL_ARCH.AppImage"
    TOOL="$CACHE/appimagetool-$TOOL_ARCH.AppImage"
  fi
fi

# appimagetool is itself an AppImage. Extract it once so the build works
# without FUSE (containers, CI, minimal systems).
TOOL_ROOT="$CACHE/appimagetool-$TOOL_ARCH-root"
if [ ! -x "$TOOL_ROOT/AppRun" ]; then
  rm -rf "$TOOL_ROOT" "$CACHE/.extract"
  mkdir -p "$CACHE/.extract"
  ( cd "$CACHE/.extract" && "$TOOL" --appimage-extract >/dev/null )
  mv "$CACHE/.extract/squashfs-root" "$TOOL_ROOT"
  rm -rf "$CACHE/.extract"
fi

OUT="$OUT_DIR/ElectroBench-$ARCH.AppImage"
rm -f "$OUT"
ARCH="$TOOL_ARCH" NO_STRIP=1 "$TOOL_ROOT/AppRun" "$APPDIR" "$OUT"
rm -rf "$APPDIR"
echo "build-appimage: wrote $OUT"
