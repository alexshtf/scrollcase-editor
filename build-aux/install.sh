#!/bin/sh
set -eu
prefix=${1:?missing installation prefix}
microtex=${2:?missing MicroTeX source directory}

install -Dm755 build/scrollcase-editor "$prefix/bin/scrollcase-editor"
install -d "$prefix/share/scrollcase-editor"
cp -R "$microtex/res/." "$prefix/share/scrollcase-editor/"
install -Dm644 "$microtex/LICENSE" "$prefix/share/licenses/scrollcase-editor/MicroTeX"
install -Dm644 data/io.github.alexshtf.Scrollcase.desktop "$prefix/share/applications/io.github.alexshtf.Scrollcase.desktop"
for icon in data/icons/hicolor/*/apps/*.png; do
    install -Dm644 "$icon" "$prefix/share/${icon#data/}"
done
