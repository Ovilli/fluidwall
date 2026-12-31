#!/bin/bash
# A layer-shell Wayland session: Sway in a window on Xvfb, so that it has a mouse.
[ -n "${INNER:-}" ] || INNER=1 exec dbus-run-session -- "$0" "$@"
. "$(dirname "$0")/lib.sh"
bg Xvfb :78 -screen 0 1280x720x24 >/dev/null 2>&1; until_true 50 'DISPLAY=:78 xdpyinfo >/dev/null 2>&1'
printf 'output X11-1 resolution 1280x720 position 0 0\nxwayland disable\n' > sway.conf
bg env DISPLAY=:78 WLR_BACKENDS=x11 WLR_RENDERER=pixman sway --unsupported-gpu -c "$T/sway.conf" >sway.log 2>&1
until_true 80 'ls run/wayland-* >/dev/null 2>&1' || { cat sway.log; exit 1; }
sleep 1; export XDG_CURRENT_DESKTOP=sway XDG_SESSION_TYPE=wayland WAYLAND_DISPLAY=$(basename "$(ls run/wayland-* | grep -v lock | head -1)") SWAYSOCK=$(ls run/sway-ipc.*)
picture a.png "testsrc2=s=1600x900"
shot() { grim -o "${2:-X11-1}" "$1.png"; }
move() { DISPLAY=:78 xdotool mousemove "$1" "$2"; sleep .015; }
stir() { for i in $(seq 0 30); do move $((300+i*14)) $((200+(i%12)*20)); done; }
start; until_true 50 'grep -q shows log'; sleep 1
shot rest; stir; shot s1; ok "mouse stirs" '[ $(differ rest.png s1.png) -gt 100 ]'
until_true 400 resting; shot s2; ok "heals exactly" '[ $(differ rest.png s2.png) = 0 ]'
a=$(ticks); w=$(switches); sleep 3; ok "at rest: no CPU, no wakeups" '[ $(($(ticks)-a)) -le 1 ] && [ $(($(switches)-w)) -le 3 ]'
move 640 360; sleep 1; shot c0; DISPLAY=:78 xdotool click 1; sleep .3; shot c1
ok "click ripples" '[ $(differ c0.png c1.png) -gt 20 ]'
printf '[picture]\nimage=%s\nfade=0\n' "$T/a.png" > "$CONF"; sleep 1; shot k1; ok "config: other picture, live" '[ $(differ rest.png k1.png) -gt 500 ]'
printf '[picture]\nimage=/missing.png\n' > "$CONF"; sleep 1; ok "missing picture: steps aside" alive; rm "$CONF"; sleep 2; shot k3; ok "comes back" '[ $(differ rest.png k3.png) -le 2 ]'
swaymsg -q output X11-1 scale 1.5; sleep 2; shot f1; ok "fractional scale: sharp, same picture" 'alive && [ $(differ rest.png f1.png) -le 60 ]'
swaymsg -q output X11-1 scale 1; sleep 1.5
swaymsg -q create_output; sleep 4; ok "new monitor gets a wallpaper" 'grep -q "X11-2 shows" log && alive'
shot h2 X11-2; ok "and it is not black" 'python3 - <<E
import subprocess;d=subprocess.run(["ffmpeg","-v","error","-i","h2.png","-f","rawvideo","-pix_fmt","rgb24","-vf","scale=64:-1","-"],capture_output=True).stdout;raise SystemExit(sum(d)/len(d)<15)
E'
swaymsg -q output X11-2 unplug; sleep 3; shot u1; ok "monitor unplugged: goes on" 'alive && [ $(differ rest.png u1.png) -le 2 ]'
f=$(ls /proc/$P/fd | wc -l); for _ in 1 2 3; do kill -HUP $P; sleep 1.2; done; ok "restarts do not leak files" '[ $(ls /proc/$P/fd | wc -l) -le $f ]'
# Music: listens only when asked to, and only to what is being played.
if pulseaudio --start --exit-idle-time=-1 -n -L "module-null-sink sink_name=n" -L module-native-protocol-unix 2>/dev/null; then
    ffmpeg -v error -f lavfi -i "aevalsrc='0.9*sin(2*PI*60*t)*lt(mod(t,0.5),0.12)':d=6" beat.wav
    streams() { pactl list short source-outputs | wc -l; }
    ok "music off: does not listen" '[ $(streams) = 0 ]'
    printf '[music]\nenabled=true\n' > "$CONF"; sleep 1.5; ok "music on: listens" '[ $(streams) = 1 ]'
    ok "and leaves the sound quality alone" 'pactl list source-outputs | grep -q "Sample Specification: .* 48000Hz"'
    shot q0; paplay beat.wav & sleep 3; shot q1; ok "beats stir" '[ $(differ q0.png q1.png) -gt 20 ]'
    rm "$CONF"; sleep 1.5; ok "off again: stops listening" '[ $(streams) = 0 ]'; pulseaudio --kill
fi
"$BIN" --doctor > doc 2>&1; ok "doctor: all well" '[ $? = 0 ] || { cat doc; false; }'
swaymsg -q exit; ok "compositor gone: exits" 'until_true 30 "! alive"'
finish
