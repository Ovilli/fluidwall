#!/bin/bash
# Builds in a temporary directory and runs one test: unit, x11, sway, gnome, settings or plasma.
set -e
cd "$(dirname "$0")/.."; B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
meson setup "$B/b" --prefix=/usr -Dwerror=true >/dev/null; ninja -C "$B/b" | tail -1
export LIBGL_ALWAYS_SOFTWARE=1 FLUIDWALL_SOFTWARE=1
case ${1:?which test?} in
    unit) meson test -C "$B/b" --print-errorlogs ;;
    settings) xvfb-run -a dbus-run-session -- /usr/bin/python3 tests/test_settings.py "$B/b/fluidwall" ;;
    plasma)   # Plasma only finds installed plugins, so this one is for containers
        cmake -G Ninja -S kde -B "$B/k" -DCMAKE_INSTALL_PREFIX=/usr >/dev/null; cmake --build "$B/k" | tail -1; cmake --install "$B/k" >/dev/null
        install -Dm644 data/default.jpg /usr/share/fluidwall/default.jpg; tests/plasma-session.sh "$B/b/fluidwall" ;;
    *) "tests/$1-session.sh" "$B/b/fluidwall" ;;
esac
