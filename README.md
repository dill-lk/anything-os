# Anything OS

A bootable Linux distribution whose native desktop renders **Liquid Glass** in
software or on the GPU. The desktop is a plain X11 program written in C — there
is no browser, no Electron, and no compositor inside a compositor.

It ships with:

- a window manager and shell that own the root window and composite every layer
- **two interchangeable glass renderers**: a CPU path that always works and a
  GPU path used when the machine has a 3D driver
- a graphical installer that runs in the same glass UI
- hybrid BIOS + UEFI live images, built by CI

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
sudo scripts/build-iso.sh                      # live image  -> build/AnythingOS-live.iso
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
```

`--renderer gpu` requires a working OpenGL driver and exits if there is none;
`auto` prefers the GPU and falls back to the CPU. The GPU backend degrades
per-frame to the CPU backend, so a driver failure during a session does not
become a black screen.

### Headless

```sh
Xvfb :99 -screen 0 1600x1000x24 +extension GLX &
DISPLAY=:99 ./build/native/anything-desktop --renderer cpu --screenshot out.png
```

## Tests

```sh
./scripts/test-glassparams.sh   # live material values, clamping, persistence
./scripts/test-install.sh       # installer state machine and the erase gate
./scripts/test-optics.sh        # the glass maths
./scripts/check-shader.sh       # the GLSL compiles and the uniforms match the CPU code
```

The renderers are compared by pixel against each other, not by eye. Two bugs are
recorded in the history because they were subtle and expensive: the GPU path read
a radius from the height slot, and `glUniform4f` wrote only array element 0.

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
Centre, Spotlight, notifications), live glass parameters, and the installer's
state machine and confirmation gate.

Not yet proven: **the ISO has never been booted.** There is no QEMU in the
development environment, so "it reaches a desktop" is not a claim this repository
can make. The build verifies the image's structure — both boot entries, kernel,
initrd, squashfs — but structure is not a boot. The first thing to do with a
build from CI is boot it in a VM and find out.

The installer has likewise not been run against a real disk; only its failure
paths and its gate are tested.

## Principles

1. No fake implementations and no hardcoded success. Every claim has a test.
2. The CPU renderer is always correct. The GPU renderer is an optimisation.
3. User-adjustable properties are runtime state, not compile-time constants.
4. No proprietary Apple frameworks, no DRM circumvention, no signing bypass.

## License

MIT for this project's code. See `native/liquidglass/` for the upstream material
study it was derived from and that directory's own license.
