# Anything OS

A bootable Linux distribution whose native desktop renders **Liquid Glass** in
software or on the GPU. The desktop is a plain X11 program written in C — there
is no browser, no Electron, and no compositor inside a compositor.

![The desktop, with the floating glass dock](artifacts/glass/v3/desktop-cpu.png)

It ships with:

- a window manager and shell that own the root window and composite every layer
- **two interchangeable glass renderers**: a CPU path that always works and a
  GPU path used when the machine has a 3D driver
- a graphical installer that runs in the same glass UI
- hybrid BIOS + UEFI live images, built by CI

## Apps

The desktop apps read the running machine. Nothing on these screens is a
mock-up, and a value that cannot be read is shown as unavailable rather than
filled in.

| | |
| --- | --- |
| ![Calculator](artifacts/glass/v3/calculator-cpu.png) | ![System Monitor](artifacts/glass/v3/system-monitor-cpu.png) |
| **Calculator** — precedence-aware expression engine plus a desk-calculator mode, driven by mouse or keyboard. | **System Monitor** — CPU, memory, disk and battery read from `/proc` and `/sys`, refreshed on every frame. |
| ![About This System](artifacts/glass/v3/about-cpu.png) | ![Terminal](artifacts/glass/v3/terminal-cpu.png) |
| **About** — identity, kernel and renderer, read once at startup. | **Terminal** — the session's real facts in place of the invented banner it used to print. |

## Shell surfaces

| | |
| --- | --- |
| ![Control Centre](artifacts/glass/v3/control-centre-cpu.png) | ![Spotlight](artifacts/glass/v3/spotlight-cpu.png) |
| **Control Centre** — the shell's summary panel. | **Spotlight** — search across every app, with working keyboard navigation. |
| ![Liquid Glass settings](artifacts/glass/v3/glass-settings-cpu.png) | ![Installer](artifacts/glass/v3/install-welcome.png) |
| **Settings › Liquid Glass** — 17 live material parameters, adjustable at runtime and persisted. | **Installer** — the same glass UI, with a typed confirmation before anything is erased. |

## Two images

| Image | Boots to | Writes to disk? |
| --- | --- | --- |
| `AnythingOS-live.iso` | the desktop | no — everything runs from a tmpfs overlay |
| `AnythingOS-installer.iso` | the installer | only when you type the confirmation |

Both are the same binary and the same material. The difference is baked into the
rootfs: the installer image carries `/etc/anything/install-at-startup`, which
makes the session open the installer instead of the desktop, and its GRUB menu
leads with an install entry that the live image does not offer at all.

## Build

On Debian or Ubuntu, as root (debootstrap and mksquashfs need it):

```sh
sudo scripts/build-iso.sh                              # live image  -> build/AnythingOS-live.iso
sudo ANYTHING_VARIANT=installer scripts/build-iso.sh   # installer   -> build/AnythingOS-installer.iso
```

The image needs a kernel on the build host to copy in:

```sh
sudo apt-get install linux-image-amd64 kmod
```

### Just the desktop

```sh
./scripts/build-native.sh
./build/native/anything-desktop --renderer cpu
```

Needs `libx11-dev libxft-dev libfontconfig1-dev libfreetype-dev` and DejaVu fonts.

```sh
./build/native/anything-desktop --renderer cpu|gpu|auto
./build/native/anything-desktop --ui cc|spotlight|notify|glass|install
./build/native/anything-desktop --clean --ui calc --screenshot out.png --exit
```

`--renderer gpu` requires a working OpenGL driver and exits if there is none;
`auto` prefers the GPU and falls back to the CPU. The GPU backend degrades
per-frame to the CPU backend, so a driver failure during a session does not
become a black screen.

`--clean` starts with no default windows and `--exit` writes one frame and
stops. Together they make a screenshot of a single app a claim with evidence
behind it, rather than a picture of three overlapping windows.

### Headless

```sh
Xvfb :99 -screen 0 1600x1000x24 +extension GLX &
DISPLAY=:99 ./build/native/anything-desktop --renderer cpu --screenshot out.png
```

## Tests

```sh
./scripts/run-test.sh geometry native/gfx.c     # the renderer's shapes
./scripts/run-test.sh calc native/calc.c        # the arithmetic engine
./scripts/run-test.sh sysinfo native/sysinfo.c  # the /proc and /sys readers
./scripts/test-glassparams.sh                   # live material values and clamping
./scripts/test-install.sh                       # installer state machine and erase gate
./scripts/test-optics.sh                        # the glass maths
./scripts/check-shader.sh                       # the GLSL compiles and the uniforms match the CPU code
./scripts/check-frames.py                       # the rendered frames in artifacts/ are what the README says
```

`run-test.sh NAME SOURCE...` builds one suite and writes a JUnit report to
`test-results/NAME.xml`, so a pass is a file rather than a green line someone
remembers.

The renderers are compared by pixel against each other, not by eye. Four bugs are
recorded in the history because they were subtle and expensive. The GPU path read
a radius from the height slot. `glUniform4f` wrote only array element 0. The
rounded-rect distance field added its inside term without clamping it, which
silently drew **every** rounded rect in the system about half a corner radius too
small — a 54 px dock tile rendered as 42 px. And `glass_params()` returned a
zeroed struct unless someone had loaded the parameters first, so a caller that
did not got no blur, no noise and no refraction at all: not a default, the
absence of a material.

`test-geometry.c` exists because of the SDF bug — no test had ever asked the
renderer what size shape it drew. `scripts/check-frames.py` exists because of the
other three: it reads the PNGs in `artifacts/` and asserts what the README claims
about them, so a dock tile that vanishes into the slab fails a test instead of
shipping.

## Layout

```
native/          the desktop, shell, installer and both renderers
iso/             initramfs init, session scripts, Xorg configs, GRUB menu
scripts/         build, test and CI entry points
tests/           test programs, built by the scripts above
artifacts/glass/ rendered frames from the real binary
docs/            architecture and the v1 snapshot
```

## Status, honestly

Working and tested: the desktop, both renderers, the shell surfaces (Control
Centre, Spotlight, notifications), the seven apps, live glass parameters, and the
installer's state machine and confirmation gate. 254 checks pass across seven
suites.

Not yet proven, and not claimed:

- **The ISO has never been booted.** There is no QEMU in the development
  environment, so "it reaches a desktop" is not a claim this repository can make.
  The build verifies the image's structure — both boot entries, kernel, initrd,
  squashfs — but structure is not a boot. The first thing to do with a build from
  CI is boot it in a VM and find out.
- **The installer has never been run against a real disk.** Its failure paths and
  its erase gate are tested; an actual installation is not.
- **The Control Centre's switches are not yet wired to the system.** Wi-Fi,
  Bluetooth, volume and brightness show the shape of the controls and change
  their own state, but they do not drive NetworkManager, BlueZ, PipeWire or
  `/sys/class/backlight` yet. That is the next piece of work, and until it lands
  none of those indicators should be read as reporting the machine.

## Principles

1. No fake implementations and no hardcoded success. Every claim has a test.
2. The CPU renderer is always correct. The GPU renderer is an optimisation.
3. User-adjustable properties are runtime state, not compile-time constants.
4. No proprietary Apple frameworks, no DRM circumvention, no signing bypass.

## License

MIT for this project's code. See `native/liquidglass/` for the upstream material
study it was derived from and that directory's own license.
