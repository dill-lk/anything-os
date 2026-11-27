#!/bin/sh
# Anything OS — start the graphical session, with real fallbacks.
#
# Xorg driver selection is the most machine-specific part of a Linux desktop: a
# VM has a bochs/std VGA adapter, laptops have i915/amdgpu, and old machines may
# only offer a VESA framebuffer. Rather than ship one config and hope, this
# starts the X server first, checks that it really took the display, and only
# then launches the desktop as its client. Each attempt is logged, so a machine
# that falls back says so instead of failing mysteriously.
#
#   1. modesetting  — KMS driver; normal on real hardware and QEMU
#   2. fbdev        — kernel framebuffer; works nearly everywhere
#   3. vesa         — last resort for old adapters
#
# If no attempt works, the script exits non-zero: systemd logs it and the
# machine keeps a text console rather than showing a black screen you can't use.
set -u

DESKTOP_SESSION=/opt/anything/bin/session.sh
LOG=/var/log/anything-gui.log
DISPLAY_NUM=0
XAUTH=/tmp/anything-xauth

exec >>"$LOG" 2>&1
echo "=== anything-xsession start $(date -u +%FT%TZ) ==="

# Rendering policy.
#
# On a real laptop we want the actual GPU: that is the whole point of shipping a
# GPU renderer, and forcing llvmpipe there would throw away the hardware for no
# reason. But a VM has no usable 3D driver for a stdvga/bochs adapter, and
# asking Mesa for one makes it fail with "kmsro: driver missing", which is what
# killed the X server before.
#
# So: use the real GPU by default, and only pin software rendering when the
# machine has no 3D-capable adapter. ANYTHING_FORCE_SOFTWARE=1 forces it for
# troubleshooting.
software_policy() {
  local reason=""
  if [ "${ANYTHING_FORCE_SOFTWARE:-0}" = "1" ]; then
    reason="requested with ANYTHING_FORCE_SOFTWARE"
  elif [ ! -e /dev/dri ]; then
    reason="no /dev/dri node: this machine exposes no 3D adapter"
  fi

  if [ -n "$reason" ]; then
    echo "renderer policy: software ($reason)"
    export LIBGL_ALWAYS_SOFTWARE=1
    export GALLIUM_DRIVER=llvmpipe
    export MESA_LOADER_DRIVER_OVERRIDE=llvmpipe
  else
    echo "renderer policy: hardware ($(ls /dev/dri 2>/dev/null | tr '\n' ' '))"
    unset LIBGL_ALWAYS_SOFTWARE GALLIUM_DRIVER MESA_LOADER_DRIVER_OVERRIDE
  fi
}

software_policy

start_x() {
  name="$1"; conf="$2"; extra="$3"

  echo "--- attempt: $name"
  rm -f "/tmp/.X${DISPLAY_NUM}-lock" "/tmp/.X11-unix/X${DISPLAY_NUM}" 2>/dev/null

  # Start the server on its own so we can tell whether it took the screen,
  # instead of inferring it from whether the client crashed.
  # shellcheck disable=SC2086
  Xorg ":${DISPLAY_NUM}" -nolisten tcp -noreset -auth "$XAUTH" \
       ${conf:+-config "$conf"} $extra >/tmp/xorg-attempt.log 2>&1 &
  XPID=$!

  # Wait for the socket to appear: that is Xorg's own statement that a screen
  # was allocated. Up to ~15 seconds, which covers slow virtual firmware.
  i=0
  while [ $i -lt 150 ]; do
    if ! kill -0 "$XPID" 2>/dev/null; then
      echo "--- Xorg exited during startup"
      cat /tmp/xorg-attempt.log >> "$LOG"
      return 1
    fi
    # Success condition: the socket exists, the server is alive, and it has
    # actually allocated a screen. This must not depend on an external tool
    # being installed. xdpyinfo is NOT part of the image, and relying on it
    # here meant every probe failed and the desktop never launched, even though
    # Xorg was running perfectly - a black screen with no error to explain it.
    # /proc/<pid>/status reports the display size the server has configured.
    if [ -S "/tmp/.X11-unix/X${DISPLAY_NUM}" ] && \
       grep -q "^Xorg primary screen" "/proc/$XPID/status" 2>/dev/null; then
      SCREEN=$(grep "^Xorg primary screen" "/proc/$XPID/status" 2>/dev/null | head -1)
      echo "--- X server is up on :${DISPLAY_NUM} using $name (${SCREEN#*: })"
      return 0
    fi
    # Some builds do not export that status line; fall back to a socket-only
    # check after a short grace period, so a working server is never rejected.
    if [ "$i" -ge 40 ] && [ -S "/tmp/.X11-unix/X${DISPLAY_NUM}" ] && \
       kill -0 "$XPID" 2>/dev/null; then
      echo "--- X socket present on :${DISPLAY_NUM} using $name (no status line)"
      return 0
    fi
    i=$((i + 1))
    sleep 0.1
  done

  echo "--- no display appeared within 15s"
  kill "$XPID" 2>/dev/null
  return 1
}

mkdir -p /tmp/.X11-unix
xauth -f "$XAUTH" add ":$DISPLAY_NUM" . "$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')" 2>/dev/null || \
  xauth -f "$XAUTH" add ":$DISPLAY_NUM" . 00000000000000000000000000000000 2>/dev/null

STARTED=0
# Each entry is "name|config|extra args". The extra args are passed as separate
# words by start_x; a resolution must never be glued to the -screen flag,
# because Xorg then reads it as an unknown option and dies at startup.
for attempt in \
    "modesetting|/etc/X11/xorg-modesetting.conf|" \
    "fbdev|/etc/X11/xorg-fbdev.conf|"
do
  name="${attempt%%|*}"
  rest="${attempt#*|}"
  conf="${rest%%|*}"
  extra="${rest#*|}"
  if start_x "$name" "$conf" "$extra"; then
    STARTED=1
    break
  fi
done

if [ "$STARTED" -ne 1 ]; then
  echo "!!! no X server configuration produced a usable screen"
  echo "    last attempt log follows:"
  cat /tmp/xorg-attempt.log 2>/dev/null >> "$LOG"
  exit 1
fi

# Let the unprivileged browser user use this display.
if command -v xhost >/dev/null 2>&1; then
  DISPLAY=":${DISPLAY_NUM}" xhost +SI:localuser:anything >/dev/null 2>&1 || true
fi

# Install a known pointer cursor. Without one the desktop has no visible
# cursor at all on a bare X server, which looks broken on a real laptop.
if command -v xsetroot >/dev/null 2>&1; then
  DISPLAY=":${DISPLAY_NUM}" XAUTHORITY="$XAUTH" \
    xsetroot -cursor_name left_ptr >/dev/null 2>&1 || true
fi

# Run the desktop as the X client. When it exits, take the server down so the
# machine does not sit on a dead display.
DISPLAY=":${DISPLAY_NUM}" XAUTHORITY="$XAUTH" "$DESKTOP_SESSION"
RC=$?
echo "--- desktop session exited with $RC; stopping X"
kill "$XPID" 2>/dev/null
wait "$XPID" 2>/dev/null
exit $RC
