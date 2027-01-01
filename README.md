# Fluid Wallpaper

Your wallpaper as wet paint: it flows when the mouse passes over the desktop,
ripples when you click, and slowly becomes the picture again.

[![Several wallpapers being stirred, click for the whole trailer](media/trailer.webp)](media/trailer.mp4)

[Watch the whole trailer (40 seconds)](media/trailer.mp4)

*Written by an AI, see [AI disclosure](#ai-disclosure).*

## What it does

* **Paint for every picture.** Let abstract pictures flow freely, while faces, drawings
  and scenes only bend and stay recognisable. Each picture remembers the paint you chose.
* **Nine kinds of paint,** from water to honey, lava and glass, each with sliders, and
  your own mixes to keep and share.
* **Depth.** Near things stand still while the background flows past them.
* **Reacts to more than the mouse:** clicks, dragged windows, fingers and, if you like,
  the beat of your music. It can also drift by itself.
* **Easy on the computer.** It draws nothing while nothing moves or while windows
  cover the monitor (gaps between tiles do not count), uses less detail if the graphics card is too busy, and sleeps
  while the screen is locked.
* **Follows your desktop.** Change the wallpaper as usual, or use a slideshow or a
  picture per monitor. Your own wallpaper setting is never touched.

## Where it works

| Desktop | How | Tested |
| --- | --- | --- |
| GNOME on X11 | service | daily use (48, NVIDIA), automatic test |
| GNOME on Wayland | included extension | automatic test on 48, 49 and 51; 50 should work |
| KDE Plasma 6 | wallpaper type "Fluid" | automatic test on Wayland |
| Sway | service | automatic test |
| Hyprland, niri, labwc, other layer-shell compositors | service | untested |
| Xfce, Cinnamon, MATE and others on X11 | service | untested; desktop icons drawn by the file manager may cover it |

The automatic tests run on software rendering. On real hardware NVIDIA is in daily
use, and Intel (Iris Xe) passed the tests of the fluid, X11 and Sway; reports from
AMD are welcome. It needs OpenGL 4.3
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
    preset=classic     # calm, wild, water, honey, ink, lava, glass, battery
    brush=0.055        # any slider of the settings app overrides the preset
    suit=false         # true: how far paint may travel depends on the picture
    windows=true       # windows push the paint along while you drag them
    drift=0            # above 0, up to 1: stirs itself gently now and then

    [picture]
    image=auto         # follow the desktop's wallpaper, or a file
    fit=auto           # zoom, fit, stretch, center, tile, span
    slideshow=~/Pictures/Wallpapers    # a folder, in random order
    interval=30        # minutes per picture
    depth-effect=1     # how firmly near things stand, for pictures with a depth map; 0 is off

    [power]
    fps=60
    fps-battery=30
    adaptive=true      # less detail while the graphics card is too busy

    [music]
    enabled=false      # stir to the beat of what is playing; never uses the microphone

    [monitor HDMI-1]
    image=/path/to/another.jpg

`fluidwall --show-config` prints what is in effect. *Reset all settings* on the More page
brings back the defaults, with an undo; it keeps your mixes and depth maps.

### Which paint for which picture

* **Reach** sets how far paint may travel: 1 is any distance, small values keep the
  picture recognisable.
* **Suit the reach to each picture** (off at first) decides that for you: paint flows any
  distance only in pictures that are clearly abstract and colourful, and bends gently in
  all others. It is careful on purpose, so about half of the abstract pictures are
  treated gently too.
* **Glass** is made for drawings, photos and anything with people or lines. The picture
  bends like liquid glass.
* What you choose is kept for the picture on show and comes back with it. Pictures
  without a choice of their own use your last one. *Same for all* gives every
  picture the paint you see.

*Reset the paint* puts the sliders back to how the kind of paint comes.

**Paint mixes:** the settings app copies a mix as one line of text. Send it to somebody,
who presses *Paste*.

### Depth

*Find depth* on the Picture page, or `fluidwall-depth`, works out what is near and what
is far. The page shows the result, can remove it, and has a switch that ignores all
depth maps. It suits scenes, not abstract pictures.

It runs once per picture, on your own computer. The first time, the button installs what
is missing (onnxruntime, numpy and pillow, on Debian, Fedora and Arch; it asks for your
password) and downloads the model
[Depth Anything V2 Small](https://huggingface.co/onnx-community/depth-anything-v2-small)
(27 MB, Apache-2.0).

## What works where

| | X11 | GNOME on Wayland | Sway and similar | KDE Plasma |
| --- | --- | --- | --- | --- |
| Paint, pictures, depth | yes | yes | yes | yes |
| Dragged windows | yes | yes | no | no |
| Several fingers | first finger only | yes | yes | no |
| Drift, slideshow, music | yes | yes | yes | no |
| Less detail when busy, pause behind windows | yes | yes | yes | no |

Touch is tested only on GNOME, with simulated fingers.

**Desktop icons and other GNOME extensions:** tried with 20 popular ones on GNOME 48
(Wayland), among them Dash to Dock, Dash to Panel, Blur my Shell, ArcMenu, Just
Perfection, Tiling Shell and both Desktop Icons NG. Icons stay above the paint and the
mouse still stirs beneath them. Blurred panels show the still picture.

## Something wrong?

`fluidwall --doctor` says what it is and how to fix it. Please paste its output into bug
reports; it contains no names of files, users or computers.

## Remove

    systemctl --user disable --now fluidwall       # or switch off the extension
    sudo apt remove fluidwall                      # or: ninja -C build uninstall
    rm -r ~/.config/fluidwall ~/.local/share/fluidwall ~/.cache/fluidwall    # settings, depth maps, model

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
