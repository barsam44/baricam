#!/usr/bin/env bash
# Build a true 32-bit (i386/i686) Aero Camera binary on this CachyOS machine
# using the already-installed multilib (/usr/lib32) packages.
# No Docker, no downloads.
set -euo pipefail
cd "$(dirname "$0")"

OUT=build-i386
mkdir -p "$OUT"

echo "=== [1/4] Generate C from Vala (arch-independent) ==="
valac --pkg gtk+-3.0 --pkg gmodule-2.0 --pkg gio-2.0 --pkg cairo \
      -C -d "$OUT" src/cameracore.vala src/main.vala

echo "=== [2/4] Compile V4L2 backend as i386 ==="
g++ -m32 -std=c++17 -O2 -fPIC \
    -I src $(pkg-config --cflags gtk+-3.0) \
    -c src/cameracore_v4l2.cpp -o "$OUT/cameracore_v4l2.o"

echo "=== [3/4] Compile Vala-generated C as i386 ==="
gcc -m32 -O2 -fPIC \
    -I "$OUT/src" $(pkg-config --cflags gtk+-3.0) \
    -c "$OUT/src/main.c" -o "$OUT/main.o"

echo "=== [4/4] Link i386 binary ==="
gcc -m32 -o "$OUT/aero-camera-i386" \
    "$OUT/main.o" "$OUT/cameracore_v4l2.o" \
    -L/usr/lib32 -Wl,-rpath,/usr/lib32 \
    -lgtk-3 -lgdk-3 -lpangocairo-1.0 -lcairo-gobject -lgdk_pixbuf-2.0 \
    -latk-1.0 -lpango-1.0 -lcairo -lharfbuzz -lgio-2.0 -lgobject-2.0 \
    -lglib-2.0 -ljpeg -lstdc++ -lm -pthread

file "$OUT/aero-camera-i386"
echo "=== Done: $OUT/aero-camera-i386 ==="
