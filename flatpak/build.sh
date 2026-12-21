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
cp -a /usr/lib64/libSDL2_mixer-2.0.so.0* /out/lib/ 2>/dev/null || true
cp -a /usr/lib64/libopus.so.0* /usr/lib64/libvorbis.so.0* /usr/lib64/libFLAC.so* /usr/lib64/libmpg123.so.0* /usr/lib64/libmodplug.so.1* /usr/lib64/libsamplerate.so.0* /usr/lib64/libsharedbuffer.so.0* /out/lib/ 2>/dev/null || true
cp -a /usr/lib64/libgssapi_krb5.so.2* /usr/lib64/libkrb5.so.3* /usr/lib64/libk5crypto.so.3* /usr/lib64/libkrb5support.so.0* /usr/lib64/libcom_err.so.2* /out/lib/ 2>/dev/null || true
cp -a /usr/lib64/libicu*.so.* /out/lib/ 2>/dev/null || true
cp -a /usr/lib64/libdouble-conversion.so.3* /usr/lib64/libpcre2-16.so.0* /usr/lib64/libzstd.so.1* /usr/lib64/libsqlite3.so.0* /out/lib/ 2>/dev/null || true
cp -a /usr/lib64/libb2.so.1* /usr/lib64/libz.so.2* /usr/lib64/liblzma.so.5* /usr/lib64/libbz2.so.1.0* /usr/lib64/libssl.so.3* /usr/lib64/libcrypto.so.3* /usr/lib64/libssl.so.4* /usr/lib64/libcrypto.so.4* /usr/lib64/libgcrypt.so.20* /usr/lib64/libgnutls.so.30* /usr/lib64/libtasn1.so.6* /usr/lib64/libnettle.so.9* /usr/lib64/libp11-kit.so.0* /usr/lib64/libunistring.so.2* /usr/lib64/libidn2.so.0* /usr/lib64/libpsl.so.5* /usr/lib64/libbrotli.so.1* /usr/lib64/liblz4.so.1* /usr/lib64/libxml2.so.2* /usr/lib64/libkeyutils.so.1* /out/lib/ 2>/dev/null || true
cp -a /usr/lib64/qt6/plugins/. /out/plugins/
cp -a /usr/lib64/qt6/qml/. /out/qml/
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