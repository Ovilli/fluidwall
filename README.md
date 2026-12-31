# Fluid Wallpaper

Your wallpaper as wet paint: it flows when the mouse passes over the desktop,
ripples when you click, and slowly becomes the picture again.

[![Several wallpapers being stirred, click for the whole trailer](media/trailer.webp)](media/trailer.mp4)

[Watch the whole trailer (40 seconds)](media/trailer.mp4)

*Written by an AI, see [AI disclosure](#ai-disclosure).*

It draws nothing at all while nothing moves or while a window covers the
monitor, uses less detail if the graphics card is too busy, and goes to sleep
while the screen is locked.

## Where it works

| Desktop | How | Tested |
| --- | --- | --- |
| GNOME on X11 | service | daily use (48, NVIDIA), automatic test |
| GNOME on Wayland | included extension | automatic test on 48, 49 and 51; 50 should work |
| KDE Plasma 6 | wallpaper type "Fluid" | automatic test on Wayland |
| Sway | service | automatic test |
| Hyprland, niri, labwc, other layer-shell compositors | service | untested |
| Xfce, Cinnamon, MATE and others on X11 | service | untested; desktop icons drawn by the file manager may cover it |

The automatic tests run on software rendering. On real hardware only NVIDIA has
been tried so far; reports from Intel and AMD are welcome. It needs OpenGL 4.3
and leaves your normal wallpaper alone if there is no graphics acceleration.

## Install

**Debian 13** (64-bit Intel or AMD): download `fluidwall_*_amd64.deb` from the
[latest release](https://github.com/Ovilli/fluidwall/releases/latest), for KDE also
`fluidwall-plasma_*_amd64.deb`, then in the download folder:

    sudo apt install ./fluidwall*_amd64.deb

There are no automatic updates; install a newer release the same way.

To build the packages yourself, from a checkout:

    sudo apt install build-essential devscripts
    sudo apt build-dep ./
    dpkg-buildpackage -b -uc
    sudo apt install ../fluidwall_*.deb        # and fluidwall-plasma_*.deb for KDE

Arch: `packaging/PKGBUILD`.

Anywhere else, for yourself only (needs meson and the development files of
libepoxy, gdk-pixbuf, libX11, libXi, libXrandr, libXext, wayland and
optionally libpulse):

    meson setup build --prefix=$HOME/.local
    meson install -C build

Then switch it on:

* **Most desktops:** `systemctl --user enable --now fluidwall`
* **GNOME on Wayland:** log out and in, then `gnome-extensions enable fluidwall@ovilli.github.io`
* **KDE Plasma:** build `kde/` as its `CMakeLists.txt` says (or install the package),
  then right-click the desktop, *Desktop and Wallpaper*, wallpaper type *Fluid*
* **Sway, Hyprland, niri:** if your session does not start systemd's
  `graphical-session.target`, run `fluidwall` from the compositor's configuration

## Settings

Open **Fluid Wallpaper** from the applications, or edit
`~/.config/fluidwall/config.ini`. Changes show at once.

    [fluid]
    preset=classic     # calm, wild, water, honey, ink, lava, battery
    brush=0.055        # any slider of the settings app overrides the preset
    drift=0            # above 0, up to 1: stirs itself gently now and then

    [picture]
    image=auto         # follow the desktop's wallpaper, or a file
    fit=auto           # zoom, fit, stretch, center, tile, span
    slideshow=~/Pictures/Wallpapers    # a folder, in random order
    interval=30        # minutes per picture

    [power]
    fps=60
    fps-battery=30
    adaptive=true      # less detail while the graphics card is too busy

    [music]
    enabled=false      # stir to the beat of what is playing; never uses the microphone

    [monitor HDMI-1]
    image=/path/to/another.jpg

`fluidwall --show-config` prints what is in effect.

**Paint mixes:** the settings app keeps your own mixes and copies them as one line
of text, so you can send them to somebody, who presses *Paste*.

**Depth:** *Find depth* on the Picture page, or `fluidwall-depth`, works out what is
near and what is far. Near things then stand still while the background flows past
them. It suits scenes, not abstract pictures. It runs once per picture on your own
computer, needs `python3-onnxruntime python3-numpy python3-pil`, and downloads the
model [Depth Anything V2 Small](https://huggingface.co/onnx-community/depth-anything-v2-small)
(27 MB, Apache-2.0) the first time.

**Touch and pen:** several fingers stir at once on Wayland. On X11 the first finger
and pens act as the mouse. Only GNOME's part is tested, with simulated fingers.

On KDE Plasma, drift, slideshow, music, touch, adaptive detail and the pause behind
windows are not available; the paint, the picture and depth maps are.

## Remove

    systemctl --user disable --now fluidwall       # or switch off the extension
    sudo apt remove fluidwall                      # or: ninja -C build uninstall
    rm -r ~/.config/fluidwall

Your wallpaper setting is never changed, so nothing needs to be restored.

## Tests

`tests/run.sh unit|x11|sway|gnome|settings` starts private, invisible desktops
and drives them; `plasma` installs its plugin first, so run that in a container.
`tests/packages.txt` lists what they need.

## How it works

A small fluid simulation ([Stam's stable fluids](https://pages.cs.wisc.edu/~chaol/data/cs777/stam-stable_fluids.pdf))
moves a map that says where each point of the paint came from. The photo is
looked up through that map, so it stays sharp and returns exactly.

## AI disclosure

This project was written by an AI: Claude, by Anthropic, working in Claude Code.
That covers the code, tests, packaging, icon, this documentation and the script
that generates the built-in picture. The trailer shows the real fluid engine and settings app,
filmed by a script Claude wrote; the mouse, captions and cursor are scripted.

[ovilli](https://github.com/ovilli) had the idea, decided what to build and
used the first version on their own desktop. Claude also ran the tests listed
above. Do not assume that a person has reviewed the code line by line; read it
before you rely on it, and please report what you find.

## License

MIT, see [LICENSE](LICENSE). The solver follows
[WebGL-Fluid-Simulation](https://github.com/PavelDoGreat/WebGL-Fluid-Simulation)
by Pavel Dobryakov (MIT). The built-in picture is generated by
`data/make-default.py` and is CC0.

The wallpapers seen in the trailer (`media/`) belong to their respective owners.
They are only shown as examples, are not part of the program and are **not**
covered by the licenses above. If one is yours and you want it removed, please
open an issue.
