"""The settings app writes what the wallpaper understands. Needs a display."""
import importlib.machinery
import importlib.util
import os
import sys
import tempfile
import time

from gi.repository import GLib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
home = tempfile.mkdtemp()
os.environ["XDG_CONFIG_HOME"] = home
os.environ["XDG_DATA_HOME"] = home + "/data"
os.environ["FLUIDWALL_DATA"] = ROOT + "/data"
loader = importlib.machinery.SourceFileLoader("settings", ROOT + "/settings/fluidwall-settings")
app = importlib.util.module_from_spec(importlib.util.spec_from_loader("settings", loader))
sys.dont_write_bytecode = True
loader.exec_module(app)
app.daemon = lambda: os.path.realpath(sys.argv[1])


def check(self):
    w = app.Window(self)
    w.present()
    assert not os.path.exists(app.CONFIG), "only opening it must not write"
    w.scales["brush"].set_value(.1)
    w.config.save()
    assert abs(float(w.config.effective()["brush"]) - .1) < 1e-4
    w.set_preset("honey")
    seen = w.config.effective()
    assert "brush=" not in open(app.CONFIG).read(), "a preset replaces the sliders"
    assert abs(w.scales["damping"].get_value() - float(seen["damping"])) < .06
    w.set_preset("classic")
    assert w.config.effective()["damping"] != seen["damping"]
    w.scales["swirl"].set_value(9)
    entry = type("Entry", (), {"get_text": lambda s: " my [mix]\n", "set_text": lambda s, t: None})()
    w.keep_mix(entry)
    w.set_preset("calm")
    assert list(w.mix_rows) == ["my mix"] and w.use_mix(w.mixes.get_string("my mix", "mix"))
    assert float(w.config.effective()["swirl"]) == 9
    before = open(app.CONFIG).read()
    for junk in (None, "", "hello", "fluidwall:", "fluidwall:x=1", "fluidwall:brush=nan", "fluidwall:image=/etc/passwd"):
        assert not w.use_mix(junk), junk
    assert open(app.CONFIG).read() == before
    assert app.read_mix(" fluidwall:brush=99,heal=2,preset=x\n") == {"brush": .15, "heal": 2}
    # Finding depth: every step's failure is shown, and nothing is switched on then.
    os.mkdir(tmp := os.path.join(os.environ["XDG_CONFIG_HOME"], "bin"))
    def fake(name, script):
        with open(os.path.join(tmp, name), "w") as f:
            f.write("#!/bin/sh\n" + script)
        os.chmod(f.name, 0o755)
    fake("pkexec", "exit 126"); fake("apt-get", "")
    os.environ["PATH"] = tmp + ":" + os.environ["PATH"]
    assert app.depth_installer()[:2] == ["pkexec", "/bin/sh"]
    program, ready = app.program, [False]
    app.program = lambda name: os.path.join(tmp, name) if name == "fluidwall-depth" else program(name)
    app.depth_ready = lambda: ready[0]
    def press(button):
        w.show_depth(); button.emit("clicked")
        end = time.time() + 10
        while not w.depth_status.get_subtitle().startswith(expected) and time.time() < end:
            GLib.MainContext.default().iteration(False)
        return w.depth_status.get_subtitle()
    before = w.config.effective()
    assert before["showing"] and not before["depth-map"] and not w.depth_remove.get_visible()
    expected = "Not installed"; assert press(w.depth_find).startswith(expected)
    ready[0] = True
    fake("fluidwall-depth", "echo 'no <network>' >&2; exit 1")
    expected = "no <network>"; assert press(w.depth_find) == expected
    import hashlib, shutil
    maps = os.path.join(os.environ["XDG_DATA_HOME"], "fluidwall", "depth"); os.makedirs(maps)
    with open(before["showing"], "rb") as f:
        map_file = os.path.join(maps, hashlib.sha256(f.read()).hexdigest() + ".png")
    from gi.repository import GdkPixbuf
    GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 40, 30).savev(map_file + ".new", "png", [], [])
    fake("fluidwall-depth", f'[ "$1" = "{before["showing"]}" ] && mv "{map_file}.new" "{map_file}"')
    expected = "Done"; assert press(w.depth_find).startswith(expected)
    assert w.depth_remove.get_visible() and not w.depth_find.get_visible() and w.config.effective()["depth-map"] == map_file
    assert w.config.effective()["depth"] == before["depth"], "other pictures must not be affected"
    fake("fluidwall-depth", f'[ "$1" = --remove ] && rm "{map_file}"')
    expected = "Removed"; assert press(w.depth_remove) == expected and w.depth_find.get_visible()
    # Each picture keeps the paint chosen while it was on show.
    def paint_of(name):
        w.config.set("picture", "image", f"/pics/[{name}].jpg"); w.config.save(); w.show_depth()
        return w.presets[w.kind.get_selected()], float(w.values["swirl"])
    paint_of("a"); w.set_preset("honey"); w.scales["swirl"].set_value(7)
    assert paint_of("b") == ("honey", 7), "new pictures use the last choice"
    w.set_preset("glass"); w.config.save()
    assert paint_of("a") == ("honey", 7) and paint_of("b")[0] == "glass" and w.remembered.get_visible()
    paint_of("a"); w.forget_paints(None)
    assert paint_of("a") == paint_of("b") == ("honey", 7), "same for all means the paint on show"
    paint_of("b"); w.set_preset("glass"); w.forget_paints(None)
    assert paint_of("a")[0] == paint_of("b")[0] == "glass" and not w.remembered.get_visible()
    w.set_preset("classic"); assert not w.changed.get_sensitive()
    w.scales["reach"].set_value(.23); assert w.changed.get_subtitle() == "Changed: Reach"
    w.changed.get_activatable_widget().emit("clicked")
    assert w.scales["reach"].get_value() == 1 and not w.changed.get_sensitive() and "reach=" not in open(app.CONFIG).read()
    w.set_preset("classic"); w.set_suit(True); assert w.scales["reach"].get_value() == 0
    w.set_suit(False); assert w.scales["reach"].get_value() == 1
    w.set_preset("wild"); w.config.set("music", "enabled", "true"); w.config.save()
    kept = open(app.CONFIG).read()
    fresh = w.start_over("", "reset")
    assert fresh.config.effective()["music"] == "0" and fresh.presets[fresh.kind.get_selected()] == "classic"
    assert not fresh.own_paints() and list(fresh.mix_rows) == ["my mix"]
    back = fresh.start_over(kept, "undone")
    assert open(app.CONFIG).read() == kept and back.presets[back.kind.get_selected()] == "wild"
    print("ok")
    self.quit()


class Test(app.App):
    def do_activate(self):
        try:
            check(self)
        except BaseException:
            import traceback
            traceback.print_exc()
            os._exit(1)


sys.exit(Test().run([]))
