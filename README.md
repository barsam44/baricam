# Aero Camera — Frutiger Aero, ultra-lightweight camera

A low-resource GTK3 camera app in **Vala** with two switchable Frutiger Aero themes
(**Blue/Aqua** and **Pink/Purple**). Delivered as a **32-bit i686 AppImage**
(`aero-camera-i686.AppImage`), built completely locally on CachyOS using the
already-installed multilib (`/usr/lib32`) — no Docker, no downloads.

## Features
- Live preview with resolution switcher (160×120 → 1920×1080, plus quick buttons)
- Photo capture & save (JPEG, `~/Pictures/AeroCamera`)
- Video recording (Motion-JPEG AVI, no CPU-heavy transcoding)
- 9 software color effects: Normal, Aqua, Warm, Sepia, Mono, Rose, Vivid, Negative, Mint
  (applied to preview, saved photos and recorded video; independent of webcam hardware controls)
- Horizontal/vertical mirror flip
- Thumbnail gallery of captures (click to open)
- Live theme switcher in the header bar
- Camera selector (`/dev/video0`, `/dev/video1`)

## Resource usage (measured on this machine, 640×480 preview)
| Build | RSS | Threads |
|---|---|---|
| Host OpenCV/Vala binary | ~104 MB | 22 |
| **i386 V4L2/Vala AppImage** | **~42 MB** | **6** |

AppImage size: ~14 MB (includes 59 bundled 32-bit libraries).

## Architecture
- `src/main.vala` — GTK3 UI, preview loop, adjustments, gallery, theme switching,
  zero-allocation preview Pixbuf.
- `src/cameracore.h` / `src/cameracore.vala` — shared C ABI + Vala bindings.
- `src/cameracore_v4l2.cpp` — **i386 backend**: direct V4L2 MJPG capture via MMAP,
  libjpeg-turbo decode/encode, software color effects/flip, raw MJPEG AVI
  muxer, direct thumbnail decoding (no OpenCV, no gdk-pixbuf loaders needed).
- `src/cameracore.cpp` — optional **OpenCV backend** for the native x86_64 build.
- `data/themes/aero-blue.css`, `data/themes/aero-pink.css` — Frutiger Aero CSS.

## Build

### 32-bit AppImage (local multilib, recommended)
```bash
./build-appimage.sh
```
Produces `aero-camera-i686.AppImage`. Requirements already present on this
machine: `valac`, `gcc -m32`, `g++ -m32`, `/usr/lib32` GTK3 + libjpeg,
an existing local i686 AppImage runtime, and `mksquashfs` (found locally).

### Native x86_64 (OpenCV backend)
```bash
make
./aero-camera
```

### i386 binary only (no AppImage)
```bash
./build-i386.sh
./build-i386/aero-camera-i386
```

## Run
```bash
./aero-camera-i686.AppImage
```
Works from any working directory; themes, icon and libraries are resolved from
inside the AppImage via `APPDIR` / `/proc/self/exe`.

Captures are saved to `~/Pictures/AeroCamera`.
