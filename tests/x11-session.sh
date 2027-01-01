#!/bin/bash
# A GNOME-like X11 session: Xvfb, mutter, fake login manager.
[ -n "${INNER:-}" ] || INNER=1 exec dbus-run-session -- "$0" "$@"
. "$(dirname "$0")/lib.sh"
export DISPLAY=:77 XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=x11; FAKE_BUS=$DBUS_SESSION_BUS_ADDRESS
bg Xvfb :77 -screen 0 1280x720x24 >/dev/null 2>&1; until_true 50 'xdpyinfo >/dev/null 2>&1'
mkfifo ctl; exec 9<>ctl; bg python3 "$SRC/tests/fake_logind.py" --locked <ctl 2>/dev/null
bg mutter --x11 >/dev/null 2>&1; WM=$LAST; until_true 80 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "#"'; sleep 1
picture a.png "mandelbrot=s=1600x900"; picture b.png "testsrc2=s=1600x900"
echo '<background/>' > slides.xml; printf '\377\330\377\340 broken' > bad.jpg
wallpaper() { gsettings set org.gnome.desktop.background picture-uri "file://$T/$1"; }
gsettings set org.gnome.desktop.interface color-scheme default; wallpaper a.png
shot() { ffmpeg -v error -y -f x11grab -video_size 1280x720 -draw_mouse 0 -i :77 -frames:v 1 "$1.png"; }
mapped() { for w in $(xwininfo -root -tree | awk '/"fluidwall"/{print $1}'); do xwininfo -id "$w"; done | grep -c IsViewable; }
count() { grep -c "$1" log; }
stir() { xdotool mousemove 300 260; for i in $(seq 0 40); do xdotool mousemove_relative -- 12 $(( i%14 < 7 ? 25 : -25 )); sleep .015; done; }

env -u FLUIDWALL_SOFTWARE DBUS_SYSTEM_BUS_ADDRESS=unix:path=/x "$BIN" 2>refused; ok "refuses CPU rendering" "grep -q acceleration refused"
start; sleep 1.5
ok "locked at start: waits without windows" 'alive && [ "$(mapped)" = 0 ]'
echo unlock >&9; ok "unlock: appears" 'until_true 80 "[ \$(mapped) = 1 ]"'; sleep 1
timeout 5 "$BIN" 2>/dev/null; ok "second instance leaves" '[ $? = 0 ]'
shot rest; stir; shot s1; ok "mouse stirs" '[ $(differ rest.png s1.png) -gt 100 ]'
until_true 400 resting; shot s2; ok "heals exactly" '[ $(differ rest.png s2.png) = 0 ]'
a=$(ticks); w=$(switches); sleep 3; ok "at rest: no CPU, no wakeups" '[ $(($(ticks)-a)) -le 1 ] && [ $(($(switches)-w)) -le 3 ]'
xdotool mousemove 640 360 sleep .2; sleep 1; shot c0; xdotool click 1; sleep .3; shot c1; ok "click ripples" '[ $(differ c0.png c1.png) -gt 20 ]'
echo lock >&9; sleep .5; a=$(ticks); w=$(switches); stir; ok "locked: ignores the mouse" '[ $(($(ticks)-a)) = 0 ] && [ $(($(switches)-w)) -le 2 ]'
n=$(wc -l <log); wallpaper b.png; kill -HUP $P; echo sleep >&9; echo wake >&9; sleep 2.5; ok "locked: postpones all work" '[ $(wc -l <log) = $n ]'
echo unlock >&9; ok "unlocked: catches up" 'until_true 90 "grep -q b.png log"'; sleep 2; ok "still alive" 'alive && [ $(mapped) = 1 ]'
for f in slides.xml missing.png bad.jpg; do wallpaper $f; ok "unusable wallpaper $f: steps aside" 'until_true 40 "[ \$(mapped) = 0 ]" && alive'; wallpaper a.png; until_true 40 '[ $(mapped) = 1 ]' || ok "comes back" false; done
sleep 1.5; shot f0; ok "comes back unchanged" '[ $(differ rest.png f0.png) -le 1 ]'
printf '[picture]\nimage=%s\nfade=0\n' "$T/b.png" > "$CONF"; sleep 1; shot k1; ok "config: other picture, live" '[ $(differ rest.png k1.png) -gt 500 ]'
r=$(count restarting); printf '[picture]\nimage=%s\nfade=0\n[monitor %s]\nimage=%s\n' "$T/b.png" "$(sed -n 's/^fluidwall: \(.*\) shows .*/\1/p' log | tail -1)" "$T/a.png" > "$CONF"; sleep 1; shot k2
ok "config: picture per monitor" '[ $(differ rest.png k2.png) -le 1 ] && [ $(count restarting) = $r ]'
echo garbage > "$CONF"; sleep .6; rm "$CONF"; sleep 1; ok "config: garbage and removal" alive
# Drift: moves by itself, but not where nobody can see it.
printf '[fluid]\ndrift=1\nheal=1\n' > "$CONF"; xdotool mousemove 1279 719; sleep 1; shot d0
ok "drifts by itself" 'until_true 250 "shot d1; [ \$(differ d0.png d1.png) -gt 10 ]"'
cat > cover.py <<'E'
import gi, sys; gi.require_version("Gtk", "4.0"); from gi.repository import Gtk
def go(a):
    w = Gtk.ApplicationWindow(application=a, title="cover", decorated=len(sys.argv) < 3); w.present(); getattr(w, sys.argv[1])()
a = Gtk.Application(); a.connect("activate", go); a.run([])
E
rm "$CONF"; sleep 1; bg env GDK_BACKEND=x11 GSK_RENDERER=cairo /usr/bin/python3 cover.py present >/dev/null 2>&1; W=$LAST; sleep 3
w=$(xdotool search --name "^cover$" | tail -1); xdotool mousemove 1279 719
drag() { xdotool windowsize "$w" 300 200 windowmove "$w" 200 250; sleep .5; until_true 400 resting; shot w0; for i in $(seq 40); do xdotool windowmove "$w" $((200+i*12)) 250; sleep .016; done; xdotool windowmove "$w" 200 250; sleep .3; shot w1; }
drag; ok "dragged window stirs" '[ $(differ w0.png w1.png) -gt 50 ]'
printf '[fluid]\nwindows=false\n' > "$CONF"; sleep 1; drag; ok "unless switched off" '[ $(differ w0.png w1.png) -le 5 ]'; kill $W
printf '[fluid]\ndrift=1\nheal=1\n' > "$CONF"; sleep 1
rm "$CONF"; bg env GDK_BACKEND=x11 GSK_RENDERER=cairo /usr/bin/python3 cover.py maximize bare >/dev/null 2>&1; W=$LAST; sleep 3
xprop -name cover -f _NET_WM_WINDOW_TYPE 32a -set _NET_WM_WINDOW_TYPE _NET_WM_WINDOW_TYPE_DESKTOP; until_true 400 resting; a=$(switches); stir
ok "desktop icons on top: the mouse still stirs" '[ $(($(switches)-a)) -gt 60 ]'; kill $W
sleep 1.5; xdotool mousemove 1279 719; until_true 400 resting; shot p0; bg env GDK_BACKEND=x11 GSK_RENDERER=cairo /usr/bin/python3 cover.py maximize >/dev/null 2>&1; W=$LAST; sleep 3
wallpaper b.png; sleep 2; wallpaper a.png; sleep 2; kill $W; sleep 1; shot p1; ok "picture changed behind a window: no mixture" '[ $(differ p0.png p1.png) -le 1 ]'
wallpaper b.png; sleep .5; wallpaper a.png; sleep .5; wallpaper b.png; sleep .5; wallpaper a.png; sleep 3; shot p2; ok "changed quickly: the last one shows" '[ $(differ p0.png p2.png) -le 1 ]'
printf '[fluid]\ndrift=1\nheal=1\n' > "$CONF"; sleep 1
for how in maximize fullscreen; do
    bg env GDK_BACKEND=x11 GSK_RENDERER=cairo /usr/bin/python3 cover.py $how >/dev/null 2>&1; W=$LAST; sleep 3.5
    a=$(ticks); sleep 24; ok "$how: nothing is drawn behind it" '[ $(($(ticks)-a)) -le 3 ]'; kill $W; sleep 1
done
# Two tiles with gaps, as tiling extensions leave them; the mouse crosses the middle one.
rm "$CONF"; sleep 1
for side in 0 1; do bg env GDK_BACKEND=x11 GSK_RENDERER=cairo /usr/bin/python3 cover.py present bare >/dev/null 2>&1; eval "W$side=$LAST"; done; sleep 3
i=0; for w in $(xdotool search --name "^cover$"); do xdotool windowsize "$w" 628 704 windowmove "$w" $((8+i*636)) 8; i=$((i+1)); done
sleep 1; until_true 400 resting; shot g0; for y in $(seq 100 15 600); do xdotool mousemove 640 "$y"; sleep .015; done; shot g1
ok "tiles: the mouse in the gap stirs nothing" '[ $(differ g0.png g1.png) = 0 ]'
kill $W1; sleep 1; stir; shot g2; ok "one tile gone: stirs again" '[ $(differ g0.png g2.png) -gt 50 ]'; kill $W0
xdotool mousemove 1279 719; printf '[fluid]\ndrift=1\nheal=1\n' > "$CONF"; sleep 1
ok "window gone: drifts again" 'until_true 250 "shot d1; [ \$(differ d0.png d1.png) -gt 10 ]"'
# Slideshow: skips what is no picture, falls back if there is none.
mkdir show; cp b.png show/x.png; cp bad.jpg show/a.jpg; n=$(count .)
printf '[picture]\nslideshow=%s\ninterval=1\nfade=0\n' "$T/show" > "$CONF"; ok "slideshow" 'until_true 40 "tail -1 log | grep -q show/x.png"'
rm show/x.png; cp a.png show/y.png; ok "slideshow moves on" 'until_true 640 "tail -1 log | grep -q show/y.png"'
rm show/*; printf '[picture]\nslideshow=%s\n' "$T/show" > "$CONF"; ok "empty slideshow: own wallpaper" 'until_true 60 "tail -1 log | grep -q a.png" && alive'
printf '[fluid]\ndetail=256\n[power]\nfps=240\n' > "$CONF"; sleep 1; stir; stir; stir; ok "slow graphics: less detail" 'grep -q "less detail" log && alive'
rm "$CONF"; sleep 1
kill -HUP $P; sleep 2; "$BIN" --doctor > doc 2>&1; ok "doctor: all well, also after starting over" '[ $? = 0 ] && grep -q "wallpaper is running" doc'
ok "doctor: names no files" '! grep -E "$T|a\.png" doc'
env -u FLUIDWALL_SOFTWARE "$BIN" --doctor > doc 2>&1; ok "doctor: no acceleration" 'grep -q "PROBLEM  no graphics acceleration" doc'
echo '[broken' > "$CONF"; "$BIN" --doctor > doc 2>&1; ok "doctor: damaged settings" 'grep -q "PROBLEM  the settings file is damaged" doc'; rm "$CONF"; sleep 1
f=$(ls /proc/$P/fd | wc -l); for _ in 1 2 3 4 5; do kill -HUP $P; sleep 1; done; ok "restarts do not leak files" '[ $(ls /proc/$P/fd | wc -l) -le $f ]'
kill -9 $WM; sleep .5; bg mutter --x11 >/dev/null 2>&1; sleep 4; shot m0; stir; shot m1; ok "window manager crash: still flows" 'alive && [ $(differ m0.png m1.png) -gt 100 ]'
finish
