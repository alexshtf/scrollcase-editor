#!/bin/sh
set -eu
ulimit -c 0

# Never send input, clipboard requests or application opens to the user's session.
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY DBUS_SESSION_BUS_ADDRESS AT_SPI_BUS_ADDRESS NO_AT_BRIDGE GTK_THEME
work=$(mktemp -d "${TMPDIR:-/tmp}/scrollcase-tests.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export HOME="$work/home" TMPDIR="$work/tmp" XDG_RUNTIME_DIR="$work/run"
export XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache"
export XDG_DATA_HOME="$work/data" XDG_STATE_HOME="$work/state"
mkdir -m 700 "$HOME" "$TMPDIR" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" \
    "$XDG_DATA_HOME" "$XDG_STATE_HOME"

export LC_ALL=C.UTF-8 LANGUAGE=C GSETTINGS_BACKEND=memory GIO_USE_VFS=local
export GDK_BACKEND=x11 GDK_DEBUG=no-portals GSK_RENDERER=cairo G_DEBUG=fatal-criticals
export GDK_SCALE=1 GDK_DPI_SCALE=1 GDK_DISABLE=gl,vulkan GTK_A11Y=none
if [ "$1" = --e2e ]; then
    shift
    SCROLLCASE_BIN=$(realpath -e -- "${SCROLLCASE_BIN:-build/scrollcase-editor}")
    export SCROLLCASE_BIN SCROLLCASE_E2E_SESSION=1
fi

xvfb-run -a -s '-screen 0 1440x1000x24' dbus-run-session -- timeout -k 5s 180s "$@"
