// Starts the fluidwall renderer as a trusted Wayland client, keeps its windows
// behind everything, and tells it where the mouse is over the bare desktop.
// GNOME disables extensions on the lock screen, which stops the renderer too.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const TITLE = /^fluidwall:(\d+)$/;
// Desktop icon extensions (DING and its relatives) cover the desktop with a see-through window.
const ICONS = /^@!-?\d+,-?\d+;\w*B/;
const isOurs = w => TITLE.test(w.title ?? '');
const isIcons = w => !isOurs(w) && (w.window_type === Meta.WindowType.DESKTOP || ICONS.test(w.title ?? ''));
const encoder = new TextEncoder();

export default class FluidWallpaper extends Extension {
    enable() {
        if (Meta.is_wayland_compositor?.() === false)   // gone in GNOME 51, which is always Wayland
            return;
        this._fingers = new Set();
        this._failures = 0;
        global.display.connectObject('window-created', (_d, w) => this._adopt(w), this);
        global.display.connectObject('grab-op-begin', (_d, w) => this._drag(w), 'grab-op-end', () => this._drag(null),
            'restacked', () => this._restacked(), this);
        global.stage.connectObject('captured-event', (_s, e) => this._event(e), this);
        Main.layoutManager.connectObject('monitors-changed', () => this._later(1000), this);
        this._later(500);
    }

    disable() {
        this._drag(null);
        this._watchPointer(false);
        global.display.disconnectObject(this);
        global.stage.disconnectObject(this);
        Main.layoutManager.disconnectObject(this);
        if (this._timer)
            GLib.source_remove(this._timer);
        this._timer = 0;
        this._stop();
        this._fingers = null;
    }

    _later(ms) {
        if (this._timer)
            GLib.source_remove(this._timer);
        this._timer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            this._timer = 0;
            this._start();
            return GLib.SOURCE_REMOVE;
        });
    }

    _program() {
        const beside = GLib.build_filenamev([GLib.get_home_dir(), '.local', 'bin', 'fluidwall']);
        return GLib.find_program_in_path('fluidwall') ??
            (GLib.file_test(beside, GLib.FileTest.IS_EXECUTABLE) ? beside : null);
    }

    _start() {
        this._stop();
        const program = this._program();
        if (!program) {
            console.warn('fluidwall: the fluidwall program is not installed');
            return;
        }
        const launcher = new Gio.SubprocessLauncher({flags: Gio.SubprocessFlags.STDIN_PIPE});
        launcher.setenv('FLUIDWALL_GNOME', Main.layoutManager.monitors.map((m, i) =>
            [i, m.x, m.y, m.width, m.height, m.geometry_scale > 1 ? m.geometry_scale : global.display.get_monitor_scale(i)].join(':')).join(';'), true);
        launcher.setenv('FLUIDWALL_BACKEND', 'wayland', true);
        const argv = [program];
        try {
            if (Meta.WaylandClient.new_subprocess) {   // GNOME 49 and later
                this._client = Meta.WaylandClient.new_subprocess(global.context, launcher, argv);
                this._process = this._client.get_subprocess();
            } else {
                this._client = Meta.WaylandClient.new(global.context, launcher);
                this._process = this._client.spawnv(global.display, argv);
            }
        } catch (e) {
            console.error(`fluidwall: ${e.message}`);
            return;
        }
        const process = this._process, started = GLib.get_monotonic_time();
        this._stdin = process.get_stdin_pipe();
        process.wait_async(null, () => {
            if (process !== this._process)
                return;   // we stopped it ourselves
            this._stop();
            // It leaves on purpose to start over; give up if it cannot run at all.
            this._failures = GLib.get_monotonic_time() - started > 20e6 ? 0 : this._failures + 1;
            if (this._failures < 5)
                this._later(1000);
            else
                console.warn('fluidwall: the renderer keeps stopping, giving up');
        });
    }

    _stop() {
        const process = this._process;
        this._process = this._client = this._stdin = null;
        process?.send_signal(15);
    }

    _adopt(window) {
        if (!this._client?.owns_window(window))
            return;
        if (window.set_type) {   // GNOME 49 and later
            window.set_type(Meta.WindowType.DESKTOP);
            window.hide_from_window_list();
        } else {
            this._client.make_desktop(window);
            this._client.hide_from_window_list(window);
        }
        const place = () => {
            const index = Number(TITLE.exec(window.title ?? '')?.[1] ?? -1);
            const m = Main.layoutManager.monitors[index];
            if (!m)
                return;
            window.stick();
            const r = window.get_frame_rect();
            if (r.x !== m.x || r.y !== m.y)
                window.move_frame(false, m.x, m.y);
            window.lower();
        };
        window.connectObject('notify::title', place, 'position-changed', place, 'shown', place, this);
        place();
    }

    // Events over windows go to those windows; what arrives here with the
    // background underneath is the bare desktop.
    _event(event) {
        const type = event.type();
        if (type >= Clutter.EventType.TOUCH_BEGIN && type <= Clutter.EventType.TOUCH_CANCEL)
            return this._touch(event, type);
        if (type !== Clutter.EventType.MOTION && type !== Clutter.EventType.BUTTON_PRESS)
            return Clutter.EVENT_PROPAGATE;
        const [x, y] = event.get_coords();
        const monitors = Main.layoutManager.monitors;
        const i = monitors.findIndex(m => x >= m.x && y >= m.y && x < m.x + m.width && y < m.y + m.height);
        const over = i >= 0 && !Main.overview.visible && !Main.modalCount &&
            Main.layoutManager._backgroundGroup.contains(global.stage.get_event_actor(event));
        if (over)
            this._send(`${type === Clutter.EventType.MOTION ? 'm' : 'c'} ${i} ${x - monitors[i].x} ${y - monitors[i].y}\n`);
        else if (this._over)
            this._send('l\n');
        this._over = over;
        return Clutter.EVENT_PROPAGATE;
    }

    // Reports where a window is while it is being moved; null when it is let go.
    _drag(window) {
        if (this._dragged) {
            this._dragged.disconnectObject(this);
            this._send(`x ${this._dragged.get_stable_sequence()}\n`);
        }
        this._dragged = window;
        if (!window)
            return;
        const report = () => {
            const r = window.get_frame_rect();
            this._send(`w ${window.get_stable_sequence()} ${r.x} ${r.y} ${r.width} ${r.height}\n`);
        };
        window.connectObject('position-changed', report, 'unmanaging', () => this._drag(null), this);
        report();
    }

    // Desktop icons belong above the wallpaper, whoever came last.
    _restacked() {
        const desktop = global.get_window_actors().map(a => a.meta_window).filter(w => isOurs(w) || isIcons(w));
        const lowest = desktop.findIndex(w => isIcons(w));
        if (lowest >= 0)
            desktop.slice(lowest).filter(isOurs).forEach(w => w.lower());
        this._watchPointer(lowest >= 0);
    }

    // The mouse over their window is not reported to the shell, so it has to be followed.
    _watchPointer(on) {
        if (on === !!this._tracker)
            return;
        if (on) {
            this._tracker = global.backend.get_cursor_tracker?.() ?? Meta.CursorTracker.get_for_display(global.display);
            this._tracker.track_position?.();
            this._tracker.connectObject('position-invalidated', () => this._overIconsWindow(), this);
        } else {
            this._tracker.disconnectObject(this);
            this._tracker.untrack_position?.();
            this._tracker = null;
        }
    }

    _overIconsWindow() {
        const [x, y] = global.get_pointer();
        let actor = global.stage.get_actor_at_pos(Clutter.PickMode.REACTIVE, x, y);
        while (actor && !(actor instanceof Meta.WindowActor))
            actor = actor.get_parent();
        const over = !!actor && isIcons(actor.meta_window) && !Main.overview.visible && !Main.modalCount;
        const monitors = Main.layoutManager.monitors;
        const i = monitors.findIndex(m => x >= m.x && y >= m.y && x < m.x + m.width && y < m.y + m.height);
        if (over && i >= 0)
            this._send(`m ${i} ${x - monitors[i].x} ${y - monitors[i].y}\n`);
        else if (this._overIcons)
            this._send('l\n');
        this._overIcons = over;
    }

    // A finger that goes down on the bare desktop is followed until it is lifted.
    _touch(event, type) {
        const slot = event.get_event_sequence().get_slot();
        const [x, y] = event.get_coords();
        const monitors = Main.layoutManager.monitors;
        if (type === Clutter.EventType.TOUCH_BEGIN && !Main.overview.visible && !Main.modalCount &&
            Main.layoutManager._backgroundGroup.contains(global.stage.get_event_actor(event)))
            this._fingers.add(slot);
        if (!this._fingers.has(slot))
            return Clutter.EVENT_PROPAGATE;
        const i = monitors.findIndex(m => x >= m.x && y >= m.y && x < m.x + m.width && y < m.y + m.height);
        if (type === Clutter.EventType.TOUCH_END || type === Clutter.EventType.TOUCH_CANCEL) {
            this._fingers.delete(slot);
            this._send(`e ${slot}\n`);
        } else if (i >= 0) {
            this._send(`t ${slot} ${i} ${x - monitors[i].x} ${y - monitors[i].y}\n`);
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _send(line) {
        try {
            // Never let a stuck renderer block the shell: skip movement if the pipe is full.
            if (this._stdin?.is_writable())
                this._stdin.write_nonblocking(encoder.encode(line), null);
        } catch {
            // it is just leaving
        }
    }
}
