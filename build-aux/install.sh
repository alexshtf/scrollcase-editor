#!/bin/sh
set -eu
prefix=${1:?missing installation prefix}
microtex=${2:?missing MicroTeX source directory}

install -Dm755 build/folio "$prefix/bin/folio"
install -d "$prefix/share/folio"
cp -R "$microtex/res/." "$prefix/share/folio/"
install -Dm644 "$microtex/LICENSE" "$prefix/share/licenses/folio/MicroTeX"
install -Dm644 data/io.github.folio.Markdown.desktop "$prefix/share/applications/io.github.folio.Markdown.desktop"
