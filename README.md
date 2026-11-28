# onboard-cpp

An on-screen keyboard for touch screens: a C++20 / GTK 3 port of
[Onboard](https://github.com/onboard-osk/onboard). It reads Onboard's
layouts (`.onboard` + SVG) and themes (`.theme`, `.colors`) unchanged and
draws them the same way, but starts in a fraction of the time and memory of
the Python original, which matters on a Raspberry Pi.

It runs on X11 and on Wayland compositors with the layer-shell protocol
(labwc — the Raspberry Pi OS desktop — wayfire, sway), and is packaged as
`onboard-cpp` so it can be installed next to the stock `onboard` package.

## Status

Ported from Onboard:

- Layout engine for all bundled layouts: key templates, keysym rules,
  `layout=` sublayouts, ANSI/ISO physical variants, layers, labels from the
  system keymap (so `de`, `fr`, … layouts get the right legends)
- Themes and color schemes: flat, gradient and dish key styles, shadows,
  embossed labels, secondary labels, images
- Typing logic: delayed and single stroke, sticky modifiers (latch, lock,
  cycle, double-click), Alt handling, layer switching, snippets,
  auto-repeat, long-press accent popups with tap or slide-to-select,
  multi-touch
- Window: floating with move/resize, docking with reserved screen space
  (struts on X11, exclusive zone on Wayland), landscape/portrait
  geometry, floating icon to bring the hidden keyboard back
- D-Bus interface `org.onboard.Onboard` (Show, Hide, ToggleVisible,
  Visible, AutoShowPaused) compatible with Onboard
- Auto-show when a text field gets focus (AT-SPI)
- Key synthesis through XTest (X11) or a virtual uinput keyboard (Wayland)
- Preferences dialog: layout, theme, window, docking, key behavior,
  snippets, start at login

Not ported (yet): word suggestions/prediction, the emoji and symbol
palettes (their pages are left out of the layouts), scanning for switch
access, mouse click helpers, the theme editor and layout-specific settings.

## Install on a Raspberry Pi

Every push builds `arm64` and `armhf` packages for Debian 12 *bookworm* and
13 *trixie* (Raspberry Pi OS is based on them). Download the artifact that
matches your system from the repository's **Actions** tab (or a release),
then:

```sh
sudo apt install ./onboard-cpp_*_arm64.deb
onboard-cpp            # or: Menu → Accessories → Onboard (C++)
```

`apt install ./file.deb` pulls in the runtime libraries. To start the
keyboard at login, open its preferences (the ☰ key) and tick *Start
automatically at login*.

### Raspberry Pi OS (labwc, Wayland)

- The keyboard runs as a native layer-shell surface: it never takes the
  focus away from the application you type into.
- Keys are sent through `/dev/uinput`. The package installs a udev rule
  that gives the logged-in user access and loads the `uinput` module. If
  typing does nothing right after installing, log out and back in (or
  reboot) once.
- Key labels follow the keyboard layout configured in Raspberry Pi
  Configuration (`XKB_DEFAULT_LAYOUT` in `~/.config/labwc/environment`,
  falling back to `/etc/default/keyboard`).
- Raspberry Pi OS ships *squeekboard*. Disable it (Raspberry Pi
  Configuration → Display → On-screen keyboard, or `raspi-config`) so the
  two keyboards don't compete.
- Docking: `onboard-cpp --dock` keeps the keyboard at the bottom edge and
  makes maximized windows end above it.

On compositors without layer-shell, onboard-cpp restarts itself on
XWayland and still types into all applications through uinput.

### X11 (older Raspberry Pi OS, other desktops)

XTest is used for typing; nothing needs to be configured. Use
`--key-synth=uinput` if XTest isn't available.

## Usage

```
onboard-cpp [-l LAYOUT] [-t THEME] [-s WxH] [-x X -y Y] [--dock] [--hidden]
onboard-cpp --toggle | --show          # control a running keyboard
onboard-cpp --list-layouts | --list-themes
```

Run `onboard-cpp --help` or `man onboard-cpp` for all options.

Keys in the right column of the default *Compact* layout: hide, move (drag
it), switch between letters and numbers/functions, preferences. Modifiers
latch on the first tap and lock on the second. Long-press a letter for
accented variants. Drag the window edges to resize.

Show and hide from a panel button, a script or a GPIO handler:

```sh
gdbus call --session --dest org.onboard.Onboard \
    --object-path /org/onboard/Onboard/Keyboard \
    --method org.onboard.Onboard.Keyboard.ToggleVisible
```

`onboard-cpp-render` draws a layout into a PNG without a display, e.g.
`onboard-cpp-render -l Compact -t ModelM -o compact.png`.

## Configuration

Settings are stored in `~/.config/onboard-cpp/onboard-cpp.conf`, defaults
can be placed in `/etc/onboard-cpp/onboard-cpp.conf` (same format; useful for
images and kiosk setups):

```ini
[main]
layout=Compact            # name from --list-layouts, or a path
theme=Nightshade          # name from --list-themes, or a path
start-hidden=false

[keyboard]
key-synth=auto            # auto, xtest, uinput
sticky-key-behavior=all=cycle   # cycle, dblclick, latch, lock, push
long-press-delay=0.5
touch-feedback-enabled=false
physical-layout=auto      # auto, ansi, iso

[window]
docking-enabled=false
docking-edge=bottom
dock-expand=true
docking-shrink-workarea=true
force-to-top=false
keep-aspect-ratio=false

[icon-palette]
enabled=true

[auto-show]
enabled=false             # needs the AT-SPI accessibility bus

[snippets]
0=Hi|Hello world
```

Own layouts and themes go into `~/.local/share/onboard-cpp/layouts/` and
`~/.local/share/onboard-cpp/themes/`; Onboard's files work as they are.

## Building from source

Debian/Raspberry Pi OS build dependencies:

```sh
sudo apt install build-essential cmake ninja-build pkg-config \
    libgtk-3-dev librsvg2-dev libpugixml-dev libx11-dev libxtst-dev \
    libgtk-layer-shell-dev libatspi2.0-dev
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
ONBOARD_CPP_DATA_DIR=$PWD/data build/onboard-cpp     # run without installing
sudo cmake --install build                           # installs into /usr/local
```

With `/usr/local` as prefix the udev rule ends up in
`/usr/local/lib/udev/rules.d`, which udev doesn't read; copy it to
`/etc/udev/rules.d/` for Wayland. Build options: `ONBOARD_WITH_X11`,
`ONBOARD_WITH_UINPUT`, `ONBOARD_WITH_LAYER_SHELL`, `ONBOARD_WITH_ATSPI`,
`ONBOARD_BUILD_TESTS` (all `ON`; the optional libraries are used when found).

Build the Debian package yourself:

```sh
sudo apt install debhelper devscripts
dpkg-buildpackage -us -uc -b     # → ../onboard-cpp_*.deb
```

`tests/e2e/run.sh` runs the keyboard under Xvfb, taps keys and checks what an
X11 client receives (see the comment at the top of the script).

### Source layout

| Directory       | Contents                                                        |
|-----------------|-----------------------------------------------------------------|
| `src/core`      | Layout model and loader, geometry, themes, color schemes, typing logic, config — no GTK |
| `src/render`    | Cairo/Pango rendering of keys and layouts                        |
| `src/platform`  | Keymap access, XTest and uinput key synthesis                    |
| `src/ui`        | GTK windows, popups, icon, D-Bus service, auto-show, preferences |
| `data`          | Onboard's layouts, themes and icons; desktop file, udev rule, man pages |
| `tests`         | Unit tests (`onboard-tests`) and the Xvfb end-to-end script      |

## License

GPL-3.0-or-later, like Onboard. The layouts, themes and icons in `data/` are
Onboard's (see `AUTHORS.onboard`); the C++ code is a translation of Onboard's
Python sources by its original authors Chris Jones, Francesco Fumanti, Gerd
Kohlberger, marmuta and contributors.
