#!/bin/bash
# Plasma on Wayland: KWin in a window on Xvfb. Expects the plugin to be installed.
[ -n "${INNER:-}" ] || INNER=1 exec dbus-run-session -- "$0" "$@"
. "$(dirname "$0")/lib.sh"; unset GSETTINGS_BACKEND
bg Xvfb :79 -screen 0 1280x720x24 >/dev/null 2>&1; until_true 50 'DISPLAY=:79 xdpyinfo >/dev/null 2>&1'
export XDG_CURRENT_DESKTOP=KDE XDG_SESSION_TYPE=wayland KDE_FULL_SESSION=true KDE_SESSION_VERSION=6 QT_QPA_PLATFORM=wayland
printf '[Containments][1]\nactivityId=\nformfactor=0\nimmutability=1\nlastScreen=0\nlocation=0\nplugin=org.kde.plasma.folder\nwallpaperplugin=io.github.ovilli.fluidwall\n' > cfg/plasma-org.kde.plasma.desktop-appletsrc
bg env -u QT_QPA_PLATFORM kwin_wayland --x11-display :79 --width 1280 --height 720 --no-lockscreen --socket wayland-k >kwin.log 2>&1
until_true 100 '[ -S run/wayland-k ]' || { cat kwin.log; exit 1; }; sleep 2
export WAYLAND_DISPLAY=wayland-k; bg /usr/lib/x86_64-linux-gnu/libexec/kactivitymanagerd >/dev/null 2>&1; sleep 1; plasmashell --no-respawn >>log 2>&1 & P=$!; PIDS+=($P); sleep 12
# A fresh configuration directory gets its own containment: switch its wallpaper by script.
dbus-send --session --print-reply --dest=org.kde.plasmashell /PlasmaShell org.kde.PlasmaShell.evaluateScript \
  string:'desktops().forEach(d => { d.wallpaperPlugin = "io.github.ovilli.fluidwall"; }); panels().forEach(p => p.remove());' >/dev/null 2>>log
sleep 5
export DISPLAY=:79
shot() { ffmpeg -v error -y -f x11grab -video_size 1280x720 -draw_mouse 0 -i :79 -frames:v 1 "$1.png"; }
stir() { for i in $(seq 0 40); do xdotool mousemove $((300+i*12)) $((200+(i%14)*18)); sleep .015; done; xdotool mousemove 1270 710; }
xdotool mousemove 1270 710; sleep 3; shot rest
ok "shows the picture" 'python3 - <<E
import subprocess;d=subprocess.run(["ffmpeg","-v","error","-i","rest.png","-f","rawvideo","-pix_fmt","rgb24","-vf","scale=64:-1","-"],capture_output=True).stdout;raise SystemExit(len(set(d))<60)
E'
stir; shot s1; ok "mouse stirs" '[ $(differ rest.png s1.png) -gt 100 ]'
sleep 25; shot s2; ok "heals" '[ $(differ rest.png s2.png) -le 3 ]'
xdotool mousemove 640 360; sleep 1; shot c0; xdotool click 1; sleep .4; shot c1; ok "click ripples" '[ $(differ c0.png c1.png) -gt 20 ]'
printf '[fluid]\npreset=honey\n' > "$CONF"; sleep 2; ok "config change: alive" alive
[ -n "${SHOTS:-}" ] && cp ./*.png "$SHOTS"/
[ $FAILED = 0 ] || tail -15 kwin.log; finish
