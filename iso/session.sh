#!/bin/sh
# Anything OS - graphical session.
#
# Starts the native desktop: a plain X11 program that composites its own
# framebuffer in software and draws with the CPU. There is no browser, no
# HTTP server and no GL in this path.
#
# This replaced an earlier Chromium-kiosk session. That approach could not work
# on the machines this OS targets: QEMU's std VGA has no Mesa driver, so
# Chromium started, sat there, and painted nothing - a black screen that looked
# exactly like a crashed system. A CPU renderer has no such dependency.
set -u

USER_NAME=anything
HOME_DIR=/home/$USER_NAME
DISPLAY_NUM="${DISPLAY_NUM:-0}"
export DISPLAY=":${DISPLAY_NUM}"

echo "=== anything-session start $(date -u +%FT%TZ) ==="
echo "display=${DISPLAY} kernel=$(uname -r)"

[ -n "${XAUTHORITY:-}" ] || XAUTHORITY="/tmp/anything-xauth"
export XAUTHORITY

# The desktop binary talks X11 directly; verify the two before launching.
if [ ! -x /opt/anything/bin/anything-desktop ]; then
  echo "!!! /opt/anything/bin/anything-desktop is missing" >&2
  exit 1
fi

if ! command -v xdpyinfo >/dev/null 2>&1; then
  echo "warning: xdpyinfo not installed, skipping display probe" >&2
else
  i=0
  while [ $i -lt 100 ]; do
    if xdpyinfo >/dev/null 2>&1; then break; fi
    i=$((i + 1))
    sleep 0.1
  done
  if ! xdpyinfo >/dev/null 2>&1; then
    echo "!!! display ${DISPLAY} is not accepting clients" >&2
    exit 1
  fi
  echo "display is accepting clients"
  xdpyinfo | grep -E 'dimensions|depth of root' | sed 's/^/  /'
fi

# The unprivileged user needs its own cookie file. The root-owned one is mode
# 0600 and cannot be read by another user, which is a real trap: the desktop
# would fail to connect while X itself looked perfectly healthy.
mkdir -p "$HOME_DIR"
if [ -f "$XAUTHORITY" ]; then
  COOKIE=$(xauth -f "$XAUTHORITY" list 2>/dev/null | head -1 | awk '{print $3}')
  if [ -n "$COOKIE" ]; then
    rm -f "$HOME_DIR/.Xauthority"
    xauth -f "$HOME_DIR/.Xauthority" add ":${DISPLAY_NUM}" . "$COOKIE" 2>/dev/null
    chown "$USER_NAME:$USER_NAME" "$HOME_DIR/.Xauthority" 2>/dev/null
    chmod 0600 "$HOME_DIR/.Xauthority"
    USER_XAUTH="$HOME_DIR/.Xauthority"
    echo "user xauthority prepared"
  fi
fi
USER_XAUTH="${USER_XAUTH:-$XAUTHORITY}"

# Confirm the desktop user can actually reach the display before handing over.
if command -v xdpyinfo >/dev/null 2>&1; then
  if runuser -u "$USER_NAME" -- env HOME="$HOME_DIR" DISPLAY="$DISPLAY" \
       XAUTHORITY="$USER_XAUTH" xdpyinfo >/dev/null 2>&1; then
    echo "desktop user can reach the display"
  else
    echo "!!! $USER_NAME cannot reach the display; starting as root instead" >&2
    USER_NAME=root
    USER_XAUTH="$XAUTHORITY"
  fi
fi

echo "starting anything-desktop as $USER_NAME"

# --demo walks through the shell (opening windows, the system menu, dock
# hover). It uses the same code paths as real input, so it is a genuine check
# that the desktop responds, not a set of painted screenshots.
DEMO_FLAG=""
if [ -f /etc/anything/demo ]; then DEMO_FLAG="--demo"; fi

# The installer image boots into the installer rather than the plain desktop.
# This is what makes the two variants genuinely different images and not two
# names for the same file: the marker is written into the rootfs at build time,
# and the same desktop binary opens a different surface because of it.
INSTALL_FLAG=""
if [ -f /etc/anything/install-at-startup ]; then
  INSTALL_FLAG="--ui install-welcome"
  echo "installer image: opening the installer"
fi

# exec so systemd tracks the actual desktop process.
# shellcheck disable=SC2086
exec runuser -u "$USER_NAME" -- env \
  HOME="$HOME_DIR" \
  DISPLAY="$DISPLAY" \
  XAUTHORITY="$USER_XAUTH" \
  /opt/anything/bin/anything-desktop $DEMO_FLAG $INSTALL_FLAG
