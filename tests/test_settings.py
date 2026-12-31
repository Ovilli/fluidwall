"""The settings app writes what the wallpaper understands. Needs a display."""
import importlib.machinery
import importlib.util
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
home = tempfile.mkdtemp()
os.environ["XDG_CONFIG_HOME"] = home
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
