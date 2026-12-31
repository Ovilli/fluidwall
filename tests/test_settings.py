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
