#!/usr/bin/env bash
# Check that this host can build and boot an Anything OS image.
set -uo pipefail
fail=0

need() {
  if command -v "$1" >/dev/null 2>&1; then
    printf '  ok   %-22s %s\n' "$1" "$(command -v "$1")"
  else
    printf '  MISS %-22s %s\n' "$1" "$2"
    fail=$((fail + 1))
  fi
}

echo "Anything OS toolchain check"
need gcc        "build-essential"
need clang      "clang"
need ld.lld     "lld"
need bison      "bison"
need flex       "flex"
need bc         "bc"
need cpio       "cpio"
need mke2fs     "e2fsprogs"
need cargo      "rustup (https://rustup.rs)"
need rustc      "rustup"
need qemu-system-x86_64 "qemu-system-x86"

echo
if [ -f /usr/include/elf.h ]; then
  echo "  ok   libelf headers"
else
  echo "  MISS libelf headers (libelf-dev)"; fail=$((fail + 1))
fi

echo
if [ "$fail" -eq 0 ]; then
  echo "toolchain complete"
else
  echo "$fail item(s) missing"
  echo
  echo "Debian/Ubuntu:"
  echo "  sudo apt-get install -y build-essential clang lld bison flex bc cpio \\"
  echo "    libelf-dev libssl-dev libncurses-dev qemu-system-x86 e2fsprogs"
fi
exit "$fail"
