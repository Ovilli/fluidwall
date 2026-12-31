#!/bin/bash
# GNOME Shell on Wayland without a screen, driven through Eval. Installs the extension privately.
[ -n "${INNER:-}" ] || INNER=1 exec dbus-run-session -- "$0" "$@"
. "$(dirname "$0")/lib.sh"
export XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=wayland XDG_DATA_HOME=$T/share PATH=$T/bin:$PATH
U=fluidwall@ovilli.github.io; mkdir -p share/gnome-shell/extensions bin; cp -r "$SRC/gnome-extension" share/gnome-shell/extensions/$U
printf '#!/bin/sh\nexec "%s" "$@" 2>>"%s"\n' "$BIN" "$T/log" > bin/fluidwall; chmod +x bin/fluidwall
picture a.png "mandelbrot=s=1600x900"
gsettings set org.gnome.desktop.background picture-uri "file://$T/a.png"; gsettings set org.gnome.desktop.interface color-scheme default
gsettings set org.gnome.desktop.notifications show-banners false; gsettings set org.gnome.shell enabled-extensions "['$U']"; gsettings set org.gnome.shell welcome-dialog-last-shown-version 99
# The shell insists on a system bus with a login manager on it.
bg dbus-daemon --session --nofork --nopidfile --address="unix:path=$T/sysbus" 2>/dev/null; until_true 50 '[ -S sysbus ]'
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$T/sysbus
mkfifo ctl; exec 9<>ctl; bg env DBUS_SESSION_BUS_ADDRESS=$DBUS_SYSTEM_BUS_ADDRESS python3 "$SRC/tests/fake_logind.py" <ctl; sleep .5
bg gnome-shell --headless --wayland --no-x11 --unsafe-mode --virtual-monitor 1280x720 >shell.log 2>&1; SHELL_PID=$LAST
js() { gdbus call --session -d org.gnome.Shell -o /org/gnome/Shell -m org.gnome.Shell.Eval "$1"; }
until_true 200 'js 1 2>/dev/null | grep -q true' || { tail -20 shell.log; exit 1; }
is() { js "$1" 2>/dev/null | grep -q "^(true, .true"; }
until_true 200 'is "!Main.layoutManager._startingUp"'; sleep 1
until_true 20 'is "Main.overview.hide(); !Main.overview.visible" || { sleep .5; false; }' || echo "FAIL overview stays open"
js 'global.vp = global.stage.context.get_backend().get_default_seat().create_virtual_device(imports.gi.Clutter.InputDeviceType.POINTER_DEVICE); 1' | grep '^(false'
until_true 150 'grep -qs shows log'; sleep 3; P=$(pgrep -f "^$BIN" | head -1)
shot() { gdbus call --session -d org.gnome.Shell.Screenshot -o /org/gnome/Shell/Screenshot -m org.gnome.Shell.Screenshot.Screenshot false false "$T/full.png" >/dev/null
    ffmpeg -v error -y -i full.png -vf crop=iw:ih-40:0:40 "$1.png"; }   # without the clock
move() { js "global.vp.notify_absolute_motion(global.get_current_time()*1000, $1, $2); 1" >/dev/null; }
stir() { js 'let i=0; imports.gi.GLib.timeout_add(0,16,()=>{global.vp.notify_absolute_motion(imports.gi.GLib.get_monotonic_time(),300+i*12,200+(i%14)*18);return ++i<40;}); 1' >/dev/null; sleep 1.2; }
ok "renderer runs" '[ -n "$P" ] && alive'; [ -n "$P" ] || { grep -v '^$' shell.log | tail -40; js 'JSON.stringify([Main.extensionManager.lookup("fluidwall@ovilli.github.io")?.state, Main.extensionManager.lookup("fluidwall@ovilli.github.io")?.error, Main.sessionMode.currentMode])'; finish; }
windows=$(js 'global.get_window_actors().map(a=>a.meta_window).filter(w=>w.title?.startsWith("fluidwall")).map(w=>[w.window_type,w.skip_taskbar,w.on_all_workspaces,w.get_frame_rect().x,w.get_frame_rect().y,w.get_frame_rect().width,w.get_frame_rect().height].join(" ")).join(";")')
ok "one desktop-type window, out of the way, full size: $windows" 'echo "$windows" | grep -q "1 true true 0 0 1280 720"'
move 5 600; sleep 1; shot rest; stir; shot s1; ok "mouse stirs" '[ $(differ rest.png s1.png) -gt 100 ]'
until_true 400 resting; sleep .3; shot s2; ok "heals" '[ $(differ rest.png s2.png) -le 5 ]'
move 640 360; sleep 1; shot c0
js 'const t=imports.gi.GLib.get_monotonic_time(); global.vp.notify_button(t,1,1); global.vp.notify_button(t+1000,1,0); 1' >/dev/null; sleep .4; shot c1
ok "click ripples" '[ $(differ c0.png c1.png) -gt 20 ]'
js 'const t=imports.gi.GLib.get_monotonic_time(); global.vp.notify_button(t,3,1); global.vp.notify_button(t+1000,3,0); 1' >/dev/null; sleep 1
ok "right click opens the desktop menu" 'is "Main.layoutManager._bgManagers[0].backgroundActor._backgroundMenu.isOpen"'
js 'Main.layoutManager._bgManagers[0].backgroundActor._backgroundMenu.close(); 1' >/dev/null
js 'global.vt = global.stage.context.get_backend().get_default_seat().create_virtual_device(imports.gi.Clutter.InputDeviceType.TOUCHSCREEN_DEVICE); 1' | grep '^(false'
until_true 400 resting; move 5 600; sleep .5; shot t0
js 'let i=0; const now=()=>imports.gi.GLib.get_monotonic_time(); global.vt.notify_touch_down(now(),0,300,200); global.vt.notify_touch_down(now(),1,900,200); imports.gi.GLib.timeout_add(0,16,()=>{ i++; for (const s of [0,1]) { if (i<30) global.vt.notify_touch_motion(now(),s,300+600*s,200+i*9); else global.vt.notify_touch_up(now(),s); } return i<30; }); 1' >/dev/null
sleep 1; shot t1; for s in t0 t1; do ffmpeg -v error -y -i $s.png -vf crop=iw/2:ih:0:0 $s-l.png; ffmpeg -v error -y -i $s.png -vf crop=iw/2:ih:iw/2:0 $s-r.png; done
ok "two fingers stir, left" '[ $(differ t0-l.png t1-l.png) -gt 50 ]'; ok "and right" '[ $(differ t0-r.png t1-r.png) -gt 50 ]'
cat > win.py <<'E'
import gi, sys; gi.require_version("Gtk", "4.0"); from gi.repository import Gdk, Gtk
def go(a):
    css = Gtk.CssProvider(); css.load_from_string("window { background: transparent }")
    Gtk.StyleContext.add_provider_for_display(Gdk.Display.get_default(), css, 900)
    w = Gtk.ApplicationWindow(application=a, title=sys.argv[1], default_width=300, default_height=200, decorated=sys.argv[1] == "drag")
    w.present()
    if sys.argv[1] != "drag": w.maximize()
a = Gtk.Application(); a.connect("activate", go); a.run([])
E
win() { bg env WAYLAND_DISPLAY="$(basename "$(ls run/wayland-* | grep -v lock | head -1)")" GDK_BACKEND=wayland GSK_RENDERER=cairo /usr/bin/python3 win.py "$1" >/dev/null 2>&1; W=$LAST; }
win drag
D='global.get_window_actors().map(a => a.meta_window).find(w => w.title === "drag")'
until_true 80 'is "!!($D)"'; js "($D).move_frame(true, 200, 250); 1" >/dev/null; sleep .5; until_true 400 resting; shot w0
js "const w = $D; let i = 0; global.display.emit('grab-op-begin', w, 1); imports.gi.GLib.timeout_add(0, 16, () => { i++; w.move_frame(true, 200 + 12 * (i < 40 ? i : 0), 250); if (i < 40) return true; global.display.emit('grab-op-end', w, 1); return false; }); 1" >/dev/null
sleep 1.2; shot w1; ok "dragged window stirs" '[ $(differ w0.png w1.png) -gt 50 ]'; kill $W; sleep .5
win "@!0,0;BDHF"; sleep 2; move 5 600; until_true 400 resting; shot w0; stir; shot w1; ok "desktop icons on top: the mouse still stirs" '[ $(differ w0.png w1.png) -gt 50 ]'
kill $W; sleep 1; ok "icons gone: stops following the mouse" 'is "!Main.extensionManager.lookup(\"$U\").stateObj._tracker"'
kill $P; ok "renderer dies: started again" 'until_true 100 "[ \$(grep -c shows log) -ge 2 ]"'; sleep 2; P=$(pgrep -f "^$BIN" | head -1)
gsettings set org.gnome.shell enabled-extensions "[]"; ok "disabled: renderer stops" 'until_true 50 "! alive"'
"$BIN" --doctor > doc 2>&1; ok "doctor: extension is off" 'grep -q "PROBLEM  the GNOME extension is off" doc'
gsettings set org.gnome.shell enabled-extensions "['$U']"; sleep 5; P=$(pgrep -f "^$BIN" | head -1); ok "enabled again" '[ -n "$P" ] && alive'
"$BIN" --doctor > doc 2>&1; ok "doctor: all well" '[ $? = 0 ] && grep -q "extension is on" doc || { cat doc; false; }'
kill -9 $SHELL_PID; ok "shell crash: renderer leaves" 'until_true 50 "! alive"'
grep -i "$U\|fluidwall" shell.log | grep -iE 'error|warn|exception' -A4 | head -20; [ -n "${SHOTS:-}" ] && cp ./*.png "$SHOTS"/
finish
