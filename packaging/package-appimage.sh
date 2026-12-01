#!/bin/sh
set -eu

root=$PWD
appdir=/tmp/Magic-Sand.AppDir
desktop=usr/share/applications/magicsand.desktop
icon=usr/share/icons/hicolor/256x256/apps/magicsand.png
mkdir -p "$appdir/usr/bin" "$appdir/usr/lib" "$appdir/usr/share/magic-sand" \
    "$appdir/$(dirname "$desktop")" "$appdir/$(dirname "$icon")" /release

install -m 755 bin/Magic-Sand "$appdir/usr/bin/Magic-Sand"
install -m 755 "$root/packaging/configure-kinect" "$appdir/usr/bin/configure-kinect"
cp -R bin/data "$appdir/usr/share/magic-sand/"
install -m 644 "$OF_ROOT/libs/fmodex/lib/linux64/libfmodex.so" "$appdir/usr/lib/"
convert 'icon.ico[0]' -resize 256x256 "$appdir/$icon"
cat >"$appdir/$desktop" <<'EOF'
[Desktop Entry]
Name=Magic Sand
Exec=Magic-Sand
Icon=magicsand
Type=Application
Categories=Game;Education;
Terminal=false
EOF

# Extract the packaging tools so the build does not need FUSE or privileged Docker.
for tool in linuxdeploy appimagetool; do
    mkdir "/tmp/$tool"
    (cd "/tmp/$tool" && "/opt/appimage/$tool-x86_64.AppImage" --appimage-extract >/dev/null)
done

export LD_LIBRARY_PATH="$appdir/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
/tmp/linuxdeploy/squashfs-root/AppRun --appdir "$appdir" \
    -d "$appdir/$desktop" -i "$appdir/$icon" -e "$appdir/usr/bin/Magic-Sand"

# Host USB, display and graphics libraries must match the running host drivers.
cd "$appdir/usr/lib"
rm -f libudev* libusb* libsystemd* libasound* libpulse* \
    libGL.so* libGLX* libEGL* libOpenGL* libGLdispatch* libdrm* libgbm* libvulkan* \
    libxcb* libxshmfence* libX11* libXext* libXfixes* libXdamage* libXxf86vm* \
    libXrender* libXrandr* libXi.so* libXinerama* libXcursor* libXau* libXdmcp* \
    libc.so* libpthread* libdl* librt.so* librt-*.so libm.so* ld-linux* libresolv* \
    libnss_* libstdc++.so* libgcc_s.so* libz.so*
gcc -shared -fPIC -O2 -o libmagic-sand-xwayland.so -x c "$root/packaging/xwayland.c.in"
rm -f "$appdir/AppRun"
install -m 755 "$root/packaging/AppRun" "$appdir/AppRun"

ARCH=x86_64 /tmp/appimagetool/squashfs-root/AppRun "$appdir" /release/Magic-Sand-x86_64.AppImage
rm -rf "$appdir" /tmp/linuxdeploy /tmp/appimagetool
