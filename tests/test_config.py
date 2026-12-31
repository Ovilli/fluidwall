#!/usr/bin/python3
"""Feeds good and hostile config files to `fluidwall --show-config`."""
import os, subprocess, sys, tempfile

def show(text):
    with tempfile.TemporaryDirectory() as d:
        os.mkdir(d + "/fluidwall")
        if text is not None:
            with open(d + "/fluidwall/config.ini", "wb") as f:
                f.write(text if isinstance(text, bytes) else text.encode())
        r = subprocess.run([sys.argv[1], "--show-config"], env={**os.environ, "XDG_CONFIG_HOME": d},
                           capture_output=True, text=True, timeout=10)
    assert r.returncode == 0, (text, r)
    return dict(l.split("=", 1) for l in r.stdout.splitlines()), r.stderr

base, err = show(None)
assert base["brush"] == "0.055" and base["image"] == "auto" and base["music"] == "0" and not err, (base, err)
assert len(base["presets"].split(",")) == 8
for name in base["presets"].split(","):
    v, err = show(f"[fluid]\npreset={name}\n")
    assert not err and (name == "classic") == (v == base), (name, err)
v, _ = show("[fluid]\npreset=honey\ngloss=0.25\n")
assert v["gloss"] == "0.250" and v["damping"] == "3.500", v
assert show("[fluid]\nbrush=999\nheal=-5\n[power]\nfps=100000\n")[0].items() >= {"brush": "0.300", "heal": "0.500", "fps": "240"}.items()
for bad in ("nan", "inf", "-inf", "", "abc", "1,5"):
    v, _ = show(f"[fluid]\nbrush={bad}\n")
    assert v["brush"] == "0.055", (bad, v["brush"])
assert "unknown preset" in show("[fluid]\npreset=../../x\n")[1]
for junk in ("no groups here", b"\xff\xfe\x00\x01" * 100, "[fluid\nbrush=1", "=\n[]\n"):
    assert show(junk)[0] == base, junk
assert show("[picture]\nimage=~/a b.png\n")[0]["image"] == os.path.expanduser("~/a b.png")
assert show("[picture]\nimage=file:///tmp/a%20b.png\n")[0]["image"] == "/tmp/a b.png"
v = show("[fluid]\ndrift=7\n[power]\nadaptive=false\n[picture]\nslideshow=~/pics\ninterval=0\n")[0]
assert (v["drift"], v["adaptive"], v["slideshow"], v["interval"]) == ("1.000", "0", os.path.expanduser("~/pics"), "1"), v
assert (base["drift"], base["adaptive"], base["slideshow"]) == ("0.000", "1", ""), base
print("ok")
