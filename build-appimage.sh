#!/usr/bin/env bash
# Assemble a true i686 AppImage locally, with zero downloads / no Docker.
# Uses the i686 AppImage runtime from an existing local AppImage and the local
# mksquashfs binary. All 32-bit libraries are copied from /usr/lib32.
set -euo pipefail
cd "$(dirname "$0")"

./build-i386.sh >/dev/null

MKSQ="$(find /var/lib/flatpak /usr /opt -name mksquashfs -type f -print -quit 2>/dev/null)"
if [ -z "$MKSQ" ]; then
    echo "ERROR: mksquashfs not found locally" >&2; exit 1
fi

RUNTIME_SRC="/home/parisa/Applications/nekobox-5.11.28.3-i686-linux.AppImage"
if [ ! -f "$RUNTIME_SRC" ]; then
    RUNTIME_SRC="$(find /home/parisa -maxdepth 3 -name '*-i686*.AppImage' -print -quit 2>/dev/null)"
fi
if [ -z "$RUNTIME_SRC" ]; then
    echo "ERROR: local i686 AppImage runtime source not found" >&2; exit 1
fi

APPDIR=AppDir
rm -rf "$APPDIR" aero-camera-i686.AppImage
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/share/aero-camera/themes" \
         "$APPDIR/usr/share/applications" "$APPDIR/usr/share/icons/hicolor/scalable/apps"

cp build-i386/aero-camera-i386 "$APPDIR/usr/bin/aero-camera"
chmod +x "$APPDIR/usr/bin/aero-camera"
cp data/themes/*.css "$APPDIR/usr/share/aero-camera/themes/"
cp data/aero-camera.svg "$APPDIR/usr/share/icons/hicolor/scalable/apps/aero-camera.svg"

cat > "$APPDIR/aero-camera.desktop" << 'EOF'
[Desktop Entry]
Type=Application
Name=Aero Camera
Comment=Frutiger Aero lightweight camera
Exec=aero-camera
Icon=aero-camera
Categories=AudioVideo;Video;Graphics;Photography;
Terminal=false
EOF
cp "$APPDIR/aero-camera.desktop" "$APPDIR/usr/share/applications/"

cat > "$APPDIR/AppRun" << 'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "$0")")"
export APPDIR="$HERE"
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export GDK_PIXBUF_MODULE_FILE=""
exec "$HERE/usr/bin/aero-camera" "$@"
EOF
chmod +x "$APPDIR/AppRun"

echo "=== Bundling 32-bit libraries ==="
# Gather direct dependencies recursively from /usr/lib32 (skip glibc core,
# dynamic linker, and lib32-private loader dirs).
SKIP='^(libc|libm|libpthread|libdl|librt|libresolv|libnss_|ld-linux|linux-gate)'
todo=()
mapfile -t direct < <(ldd "$APPDIR/usr/bin/aero-camera" | awk '$2=="=>" && $3 ~ /^\/usr\/lib32\// {print $3}')
todo+=("${direct[@]}")
seen=" "
copied=0
while [ ${#todo[@]} -gt 0 ]; do
    lib="${todo[0]}"
    todo=("${todo[@]:1}")
    base="$(basename "$lib")"
    case "$base" in
        libc.so.6|libm.so.6|libpthread.so.0|libdl.so.2|librt.so.1|libgcc_s.so.1|ld-linux.so.2) continue ;;
    esac
    case "$seen" in
        *" $base "*) continue ;;
    esac
    seen="$seen$base "
    cp -L "$lib" "$APPDIR/usr/lib/$base"
    copied=$((copied + 1))
    while IFS= read -r dep; do
        todo+=("$dep")
    done < <(ldd "$lib" | awk '$2=="=>" && $3 ~ /^\/usr\/lib32\// {print $3}')
done
echo "Bundled $copied 32-bit libraries"

# Extract the i686 AppImage runtime (ELF header before the squashfs)
OFFSET="$("$RUNTIME_SRC" --appimage-offset)"
head -c "$OFFSET" "$RUNTIME_SRC" > /tmp/opencode/runtime-i686
chmod +x /tmp/opencode/runtime-i686
file /tmp/opencode/runtime-i686

# Build squashfs (uncompressed-ish fast gzip for small size)
"$MKSQ" "$APPDIR" /tmp/opencode/aero.sqfs -noappend -comp gzip -Xcompression-level 9 -quiet

# Type-2 AppImage: runtime + squashfs + 8-byte trailer ("AI\002\0" + offset)
RUNTIME_SIZE="$(stat -c%s /tmp/opencode/runtime-i686)"
cat /tmp/opencode/runtime-i686 /tmp/opencode/aero.sqfs > aero-camera-i686.AppImage
python3 - "$RUNTIME_SIZE" << 'EOF'
import struct, sys
with open("aero-camera-i686.AppImage", "ab") as f:
    f.write(b"AI\x02\x00" + struct.pack("<I", int(sys.argv[1])))
EOF
chmod +x aero-camera-i686.AppImage

echo "=== Result ==="
ls -lh aero-camera-i686.AppImage
file aero-camera-i686.AppImage
./aero-camera-i686.AppImage --appimage-offset
./aero-camera-i686.AppImage --appimage-extract >/dev/null
file squashfs-root/usr/bin/aero-camera
rm -rf squashfs-root
echo "=== Done: aero-camera-i686.AppImage ==="
