#!/usr/bin/env bash
# Build and install the Qt GUI flatpak. The Qt runtime is staged in a Fedora
# 45 container so the binary matches the 26.08 flatpak runtime; the samples
# are never bundled. Run from the repository root.
set -euo pipefail
cd "$(dirname "$0")/.."

APP_ID="io.github.wegweg7979.autodrums"
MANIFEST="${APP_ID}.yml"
REPO="flatpak/repo"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

echo "== staging Qt runtime (Fedora 45) =="
podman run --rm -v "$PWD":/src:z -v "$STAGE":/out:z quay.io/fedora/fedora:45 bash -c '
set -e
dnf5 -y -q install qt6-qtbase-devel qt6-qtdeclarative-devel SDL2_mixer-devel \
    cmake ninja-build gcc-c++
cmake -S /src -B /tmp/build-flatpak -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/out
cmake --build /tmp/build-flatpak
cmake --install /tmp/build-flatpak
mkdir -p /out/lib /out/plugins/platforms /out/plugins/imageformats /out/qml
cp -a /usr/lib64/libQt6*.so.6* /out/lib/
# The Fedora libSDL2 is sdl2-compat: it dlopen()s libSDL3.so.0 at runtime, so
# SDL3 must be staged too or every launch aborts with "Failed loading SDL3
# library" (verified in a bare container). Its own deps join the closure.
cp -a /usr/lib64/libSDL2_mixer-2.0.so.0* /usr/lib64/libSDL2-2.0.so.0* /usr/lib64/libSDL3.so.0* /out/lib/
cp -a /usr/lib64/qt6/plugins/. /out/plugins/
cp -a /usr/lib64/qt6/qml/. /out/qml/
# Codec libraries SDL_mixer dlopen()s at runtime; they never appear in any
# DT_NEEDED closure, so copy them explicitly (only what this Fedora ships).
for pat in "libopus.so.0*" "libvorbis*.so.0*" "libogg.so.0*" "libFLAC.so*" "libmpg123.so.0*"; do
    for f in /usr/lib64/$pat; do
        [ -e "$f" ] && cp -a "$f" /out/lib/
    done
done
# Dependency closure of the binary, the staged libraries and every staged
# plugin: copy each resolved library (and its symlink target) into /out/lib,
# except what the 26.08 runtime already provides. The previous
# hand-maintained list had rotted: several patterns matched nothing and
# real needs (libduktape for QtQml, libcurl for QtNetwork, ...) were absent.
# The graphics/display/font stack is deliberately NOT staged: the Fedora mesa
# libEGL/libwayland-egl cannot initialize against the runtime DRI drivers
# (EGL not available -> abort on Wayland launch), so the runtime versions
# must win. Same for X11/xcb/wayland/xkbcommon/drm/gbm, fontconfig/freetype/
# harfbuzz, and the systemd/glib/dbus session libs.
python3 - <<PYEOF
import os, subprocess, sys

skip_exact = {"libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1",
              "libgcc_s.so.1", "libresolv.so.2", "ld-linux-x86-64.so.2", "linux-vdso.so.1"}
skip_prefixes = ("libEGL", "libGL", "libGLES", "libwayland", "libxcb", "libX11",
                 "libXext", "libXau", "libdrm", "libgbm", "libxkbcommon",
                 "libfontconfig", "libfreetype", "libharfbuzz", "libgraphite2",
                 "libpng16", "libsystemd", "libudev", "libselinux", "libmount",
                 "libblkid", "libffi", "libdbus", "libglib", "libgobject",
                 "libgio", "libgmodule", "libproxy", "libinput", "libevdev",
                 "libpulse", "libasound")

def skipped(soname):
    return soname in skip_exact or any(soname.startswith(p) for p in skip_prefixes)
roots = ["/out/bin/autodrums"]
for base in ("/out/lib", "/out/plugins"):
    for dirpath, _dirs, files in os.walk(base):
        roots += [os.path.join(dirpath, f) for f in files if ".so" in f]

seen = set()
queue = list(roots)
while queue:
    path = queue.pop()
    real = os.path.realpath(path)
    if real in seen or not os.path.exists(path):
        continue
    seen.add(real)
    try:
        out = subprocess.run(["ldd", path], capture_output=True, text=True, timeout=30).stdout
    except Exception:
        continue
    for line in out.splitlines():
        parts = line.split()
        for token in parts:
            if token.startswith("/") and not skipped(os.path.basename(token)):
                dest = "/out/lib/" + os.path.basename(token)
                if not os.path.exists(dest):
                    import shutil
                    try:
                        shutil.copy2(token, dest + ".tmp")
                        os.replace(dest + ".tmp", dest)
                    except Exception as e:
                        print("closure: could not copy", token, e, file=sys.stderr)
                    target = os.path.realpath(token)
                    tdest = "/out/lib/" + os.path.basename(target)
                    if target != token and not os.path.exists(tdest):
                        try:
                            shutil.copy2(target, tdest)
                        except Exception:
                            pass
                    try:
                        os.symlink(os.path.basename(target), dest) if not os.path.exists(dest) else None
                    except Exception:
                        pass
                queue.append(dest)

# Report anything still unresolved that is not runtime-provided.
missing = set()
for path in roots:
    if not os.path.exists(path):
        continue
    try:
        out = subprocess.run(["readelf", "-d", path], capture_output=True, text=True, timeout=30).stdout
    except Exception:
        continue
    for line in out.splitlines():
        if "(NEEDED)" in line:
            soname = line.split("[")[-1].rstrip("]")
            if not skipped(soname) and not os.path.exists("/out/lib/" + soname):
                missing.add(soname)
if missing:
    print("closure: still missing (runtime must provide):", " ".join(sorted(missing)), file=sys.stderr)
PYEOF
# The F42 qmldir prefers a qrc copy of the module that has no plugin; drop
# the prefer line and also expose the plugin on the plugin path.
sed -i "/^prefer /d" /out/qml/QtQuick/Controls/qmldir
mkdir -p /out/plugins/qmltoolings
cp /out/qml/QtQuick/Controls/libqtquickcontrols2plugin.so /out/plugins/
cp /out/qml/QtQuick/Controls/libqtquickcontrols2plugin.so /out/plugins/qmltoolings/
# Also expose the QML tree on the plugin path so the module and its plugin
# are found together, ahead of any built-in qrc copy.
cp -a /out/qml/. /out/plugins/
'

rm -rf flatpak/qt-runtime
mkdir -p flatpak/qt-runtime
cp -a "$STAGE"/. flatpak/qt-runtime/
mv flatpak/qt-runtime/bin/autodrums flatpak/qt-runtime/bin/autodrums-qt

echo "== building flatpak =="
rm -rf flatpak/repo
flatpak run --command=flatpak-builder --filesystem="$PWD" org.flatpak.Builder \
    --repo="$PWD/flatpak/repo" --force-clean "$APP_ID" "$PWD/$MANIFEST"
flatpak build-bundle "$PWD/flatpak/repo" "${PWD}/${APP_ID}.flatpak" "$APP_ID" master
flatpak install --user --reinstall --noninteractive "${PWD}/${APP_ID}.flatpak"
echo "Built and installed ${APP_ID}.flatpak"
echo "Run with: flatpak run ${APP_ID}"