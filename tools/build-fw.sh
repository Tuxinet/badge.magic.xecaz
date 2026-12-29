#!/bin/sh
# Build the firmware working copy (fw/) for this badge: 2 buttons, LED line T on PB6.
# The compiler comes from an unverified community mirror, so it runs in a bubblewrap sandbox:
# no network, no home folder, toolchain read-only, only fw/ writable.
#   tools/build-fw.sh [extra make arguments]
#   RADIO=1 tools/build-fw.sh               with badge-to-badge greetings, output in fw/build-radio/
#   FW=fw-ota tools/build-fw.sh SLOT=A      the two-slot working copy (one build per slot)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
FW=${FW:-fw}
if [ "${RADIO:-0}" = 1 ]; then OUT=build-radio; else OUT=build-xecaz; fi
# git runs here, outside the sandbox: a second working copy keeps its history in fw/.git, which the sandbox cannot see
# (a clone without tags: "v0" and the commit)
VERSION=$(git -C "$ROOT/$FW" describe --tags --dirty 2>/dev/null) || VERSION=v0-$(git -C "$ROOT/$FW" describe --always --dirty)
VERSION_ABBR=$(git -C "$ROOT/$FW" describe --abbrev=0 --tags 2>/dev/null) || VERSION_ABBR=v0
# main.c holds the build mark (date and time), which the update tool uses to tell builds apart: compile it every time
[ "$FW" = fw ] && touch "$ROOT/fw/src/main.c"
bwrap --unshare-all --die-with-parent \
  --ro-bind /usr /usr --symlink usr/bin /bin --symlink usr/lib /lib --symlink usr/lib64 /lib64 \
  --ro-bind /etc/alternatives /etc/alternatives --proc /proc --dev /dev --tmpfs /tmp \
  --ro-bind "$ROOT/tools/toolchain" /toolchain --bind "$ROOT/$FW" /fw --chdir /fw \
  --setenv PATH /usr/bin --setenv HOME /tmp -- \
  make -j4 KEY_COUNT=2 LED_PIN_T_B6=1 BUILD_DIR="$OUT" BADGE_RADIO="${RADIO:-0}" "VERSION=$VERSION" "VERSION_ABBR=$VERSION_ABBR" \
       PREFIX=/toolchain/RISC-V_Embedded_GCC/bin/riscv-none-embed- "$@"
# the effects scene begins at 0x34000 in the code flash (FX_OFFS in fw/src/main.c); 0x38000-0x70000 is the waiting area for a firmware update
if [ "$FW" = fw ]; then
  size=$(stat -c %s "$ROOT/fw/$OUT/badgemagic-ch582.bin")
  [ "$size" -le $((0x34000)) ] || { echo "IMAGE TOO BIG: $size bytes reaches the scene store at 0x34000" >&2; exit 1; }
  echo "image: $size bytes, $((0x34000 - size)) below the scene store"
fi
