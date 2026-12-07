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
- Auto-show when a text field gets focus (AT-SPI); typing on a physical
  keyboard hides it and keeps it from popping up for a while (30 minutes
  by default, as Onboard). On X11 this works out of the box; on Wayland
  the keyboards are read in `/dev/input`, so the user needs to be in the
  group `input` (Raspberry Pi OS's first user is). Optionally no auto-show
  at all while a keyboard is plugged in, with keyboards to ignore (e.g. a
  Pi 400's built-in one); this needs no permissions
- Key synthesis through XTest (X11) or a virtual uinput keyboard (Wayland)
- Click helpers: make the next click a secondary (right), middle, double
  or drag click — handy on touch screens (X11 and Wayland)
- Emoji and symbol palettes with category keys and inertial scrolling,
  using Onboard's EmojiOne images
- Onboard's own preferences dialog (settings.ui), plus *Start
  automatically at login*
- Window, background and inactive transparency

- Touch handles for moving/resizing with a finger (long-press the move
  key), theme editor (*Customize theme*: key style, colors per key state,
  font and attributes; New, Delete), key press sounds
- On Wayland, characters outside the system keymap (emoji, accents,
  symbols) are typed through the virtual-keyboard protocol
- Word suggestions: completion and next-word prediction from Onboard's
  language models (29 languages), learning what you type into a user model
  (Onboard's learned models are imported), spelling suggestions,
  auto-correction and auto-capitalization (hunspell or aspell), punctuation
  assistance, language menu, pause learning
- Scanning for switch access: automatic, critical overscan, step and
  directed scan, with the pointer or a switch device
- Hover click: resting the pointer clicks — anywhere on X11 (honoring the
  click helper buttons), on the keyboard itself on Wayland
- Status icon (StatusNotifierItem/AppIndicator, e.g. wf-panel-pi; the
  classic tray on X11) with Show/Hide, Preferences, Help, Quit

Options that need GNOME or mousetweaks, XEmbed, layout editing and tablet
mode detection remain greyed out in the preferences.

Memory: about 38 MB resident under X11 (most of it shared GTK libraries),
roughly a third of the Python original; word suggestions add 2–3 MB for a
language model.

## Usage

```
onboard-cpp [-l LAYOUT] [-t THEME] [-s WxH] [-x X -y Y] [--dock] [--hidden]
onboard-cpp --toggle | --show          # control a running keyboard
onboard-cpp --list-layouts | --list-themes
```

Run `onboard-cpp --help` or `man onboard-cpp` for all options.

Keys in the right column of the default *Compact* layout: hide, click
helpers (pointer icon) and move (drag it), letters, numbers/functions, and
☰ for emoji, symbols, snippets and the preferences. Modifiers latch on the
first tap and lock on the second. Long-press a letter for accented
variants. Drag the window edges to resize.

The click helper column offers middle, secondary (right), double and drag
click: tap one, then click or tap where it should happen. Tap it again to
cancel. On X11 a drag ends when the pointer rests for a second, as in
Onboard.

Word suggestions (*Preferences → Typing Assistance*) appear in a bar above
the keys of the layouts that have one (*Compact*, *Small*, …). Tap a
suggestion to complete the word; the arrow shows more. What you type is
learned only where the text field is known through AT-SPI (and never in
password fields); suggestions you pick are always learned. Learned words are
in `~/.local/share/onboard-cpp/models/<language>.lm`. Spelling suggestions
need `hunspell` and a dictionary (`hunspell-en-us`, `hunspell-de-de`, …).

Scanning (*Preferences → Universal Access*) highlights groups of keys one
after another; tap anywhere on the keyboard (or press the switch) to select.
A switch device other than the pointer is read from `/dev/input`, which
needs the user in the group `input`.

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
can be placed in `/etc/onboard-cpp/onboard-cpp.conf` using the same format.
Put comments on separate lines. Everything after `=` is part of the value.

On first launch, the floating keyboard spans the monitor's usable width and
occupies the bottom 25% of its work area. Onboard restores a saved floating
size and position on later launches. **Prevent fullscreen and maximized
windows**, enabled by default under **Window options**, rejects screen-filling
geometry and restores the keyboard to its normal size if the window manager
makes it fullscreen or maximizes it. Docking is available separately and can
reserve screen space. The automatic dock height is 25% of the monitor height.

```ini
[main]
# layout: name from --list-layouts, or a path
layout=Compact
# theme: name from --list-themes, or a path
theme=Nightshade
start-hidden=false
show-status-icon=true
# status-icon-provider: auto, AppIndicator, GtkStatusIcon
status-icon-provider=auto

[keyboard]
# key-synth: auto, xtest, uinput
key-synth=auto
# sticky-key-behavior: cycle, dblclick, latch, lock, push
sticky-key-behavior=all=cycle
long-press-delay=0.5
touch-feedback-enabled=false
# physical-layout: auto, ansi, iso
physical-layout=auto
# show-click-buttons: click helper column
show-click-buttons=false

[window]
prevent-fullscreen=true
docking-enabled=false
docking-edge=bottom
dock-expand=true
docking-shrink-workarea=true
force-to-top=false
keep-aspect-ratio=false
# window-state-sticky: show on all workspaces
window-state-sticky=true
# transparency: percent
transparency=0
enable-inactive-transparency=false
# inactive-transparency: percent, after inactive-transparency-delay seconds
inactive-transparency=50

[icon-palette]
enabled=true

[auto-show]
# enabled: needs the AT-SPI accessibility bus
enabled=false
# hide-on-key-press: typing on a physical keyboard hides the keyboard
hide-on-key-press=true
# hide-on-key-press-pause: seconds without auto-show afterwards; 0: none,
# -1: until the keyboard is shown by hand
hide-on-key-press-pause=1800
# keyboard-device-detection-enabled: no auto-show while keyboards are plugged in
keyboard-device-detection-enabled=false
# keyboard-device-detection-exceptions: keyboards that don't count, as listed in
# the preferences (vendor:product:name)
keyboard-device-detection-exceptions=

[word-suggestions]
enabled=false
auto-learn=true
spelling-suggestions-enabled=true
max-word-choices=5
wordlist-buttons=previous-predictions;next-predictions;language;hide;

[typing-assistance]
# active-language: e.g. de_DE; empty: the system language
active-language=
# spell-check-backend: hunspell, aspell
spell-check-backend=hunspell
auto-capitalization=false
auto-correction=false

[scanner]
enabled=false
# mode: Autoscan, Overscan, Stepscan, Directed
mode=Autoscan
interval=1.2
# device-name: Default: the pointer on the keyboard
device-name=Default

[universal-access]
hover-click-enabled=false
hover-click-delay=1.2
hover-click-motion-threshold=10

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

### Debian releases

Each stable tag publishes `onboard-cpp` for Debian Bookworm and Trixie on
`amd64`, `arm64` and `armhf`. CI builds in the corresponding official
Debian images, then installs the binaries in fresh images alongside Debian's
`onboard`. CI also runs the unit tests and the X11 end-to-end suite.

[`embarcos-pkg.json`](embarcos-pkg.json) is maintained by hand. It uses
`schema_version` 1 and records the repository URL, the exact release tag
selected for the EmbarcOS mirror, and the project's display name and description.

For a release, advance the version in `CMakeLists.txt` and
`debian/changelog` and update `release_tag` in `embarcos-pkg.json`.
Tag the reviewed commit with that same `vX.Y.Z`. Tag builds and publication
check the marker against the release. The build appends
`+deb12u1+YYYYMMDDHHmm` for Bookworm and `+deb13u1+YYYYMMDDHHmm` for Trixie.
The timestamp comes from the tagged source commit in UTC, so it agrees across
all architectures and retries. For example,
`onboard-cpp_0.4.3+deb13u1+202612021936_amd64.deb` upgrades the corresponding
Trixie package with version `0.4.2+deb13u1`. Advance the patch release for a
packaging-only change that produces new bytes. The build uses the same commit
timestamp for the generated changelog and Debian build date.

The workflow validates all six build outputs before it publishes the
draft release. Open the `onboard-cpp-debian-release` artifact in Actions
to inspect the same staged payload on a pull request or tag build. It
contains the runtime packages, `debian-packages.json`, `SHA256SUMS`,
and one `.buildinfo` per target. Each suite also publishes the Debian
source descriptor (`.dsc`), its source archive (`.tar.xz`), and an
`onboard-cpp-src` package with `Architecture: all`. The amd64 job builds
and install-tests the source package once per suite. It installs the same
source files under `/usr/src/onboard-cpp/`. The manifest contains the exact source commit
and each package's suite, internal version, architecture, and digest.
The release records the actual asset filenames from GitHub and links
to the tagged source. Debug packages are excluded from distribution.
The manifest is consumed by the
[EmbarcOS Debian mirror](https://github.com/EmbarcOS/embarcos-repo-deb).

To assemble downloaded matrix artifacts locally, extract them under
`dist/onboard-cpp_<suite>_<architecture>/` and run:

```sh
ci/stage-release.sh dist release
python3 ci/debian_release.py verify release --require-package onboard-cpp
python3 -m unittest discover -s ci -v
```

An interrupted tag workflow can resume an incomplete draft by verifying
existing assets and uploading missing ones. If a stable GitHub release
was published before CI attached the packages, the publisher can complete
it using the verified tag build. It preserves any identical assets and
attaches the manifest after the packages and checksums. A completed
release with the same bytes is a no-op. A content conflict requires a new
version and tag.

For an existing release, run **Complete published Debian release** from
the repository's default branch in Actions. It finds the successful
package staging job for the advertised tag and reuses that run's
verified artifact. The workflow also checks automatically when a tag
build finishes. Keep the tag in `embarcos-pkg.json` through publication.
If the workflow reports that no verified artifact is available, check the
tag run and its artifact retention. Publication uses `contents: write`.
Builds, tests, and pull-request staging use read access.

### Source layout

| Directory       | Contents                                                        |
|-----------------|-----------------------------------------------------------------|
| `src/core`      | Layout model and loader, geometry, themes, color schemes, typing logic, language models and word suggestions, scanner, config — no GTK |
| `src/render`    | Cairo/Pango rendering of keys and layouts                        |
| `src/platform`  | Keymap access, XTest and uinput key synthesis, switch devices    |
| `src/ui`        | GTK windows, popups, icon, D-Bus service, auto-show, AT-SPI text context, spell checker, hover click, status icon, preferences |
| `data`          | Onboard's layouts, themes, language models, icons, EmojiOne images and preferences UI; desktop file, udev rule, man pages |
| `tests`         | Unit tests (`onboard-tests`) and the Xvfb end-to-end script      |

## License

GPL-3.0-or-later, like Onboard. The emoji images in `data/emojione` are
EmojiOne artwork (CC-BY 4.0), as shipped with Onboard. The layouts, themes and icons in `data/` are
Onboard's (see `AUTHORS.onboard`); the C++ code is a translation of Onboard's
Python sources by its original authors Chris Jones, Francesco Fumanti, Gerd
Kohlberger, marmuta and contributors.
