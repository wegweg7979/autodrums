#!/usr/bin/env bash
# Download the MusicRadar SampleRadar drum kit into the flatpak's private
# data directory. The samples are royalty-free but not redistributable, so
# they are never part of the bundle.
set -euo pipefail

APP_ID="io.github.wegweg7979.autodrums"
URL="https://cdn.mos.musicradar.com/audio/samples/musicradar-drum-samples.zip"
SHA256="c7e6611f19023f4ba5b9a006bd7c46d8ef54ae91a2687f60d51f0f98e7a80e68"
DEST="$HOME/.var/app/$APP_ID/data/autodrums"

if [[ -f "$DEST/samples/.source-sha256" ]] &&
   [[ "$(cat "$DEST/samples/.source-sha256")" == "$SHA256" ]]; then
    echo "samples already present: $DEST/samples"
    exit 0
fi

mkdir -p "$DEST/samples"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

echo "downloading drum samples (267 MB)..."
curl -fL --retry 3 -o "$tmp/samples.zip" "$URL"
echo "$SHA256  $tmp/samples.zip" | sha256sum -c -

if command -v bsdtar >/dev/null; then
    bsdtar -xf "$tmp/samples.zip" -C "$tmp"
else
    unzip -q "$tmp/samples.zip" -d "$tmp"
fi

find "$DEST/samples" -mindepth 1 -delete
cp -a "$tmp/musicradar-drum-samples/." "$DEST/samples/"
echo "$SHA256" > "$DEST/samples/.source-sha256"
echo "samples installed in $DEST/samples"
