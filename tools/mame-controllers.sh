#!/bin/sh
# tools/mame-controllers.sh OUT_DIR [plain|dials]
#
# The frame kernel's controller reports on MAME's ColecoVision: a Lua
# script (tools/mame/controllers.lua) presses each direction, both fire
# buttons and every keypad key of controller 2, then of controller 1, and
# reads the kernel's reports as the cart's bus loop does. It prints
# "controllers: ok" when every one came out as cvf_input2() and cvf_input()
# give it.
#
# The kernel is gbkernel.asm built with CONTROLLER2, or as plugins without
# it have it with "plain" (then controller 1 only, and nothing may be
# reported where controller 2's go).
#
# With "dials" it's the kernel built with DIALS and MAME's Super Action
# Controllers (tools/mame/dials.lua): their rollers turned each way, the
# video RAM checked meanwhile, and "dials: ok".
#
# Needs mame, sjasmplus and the ColecoVision BIOS (MAME_ROMPATH=dir, holding
# coleco.zip; tools/mame/bios.sh says what it is, and this says what's
# missing). MAME runs headless: no window, no sound, a time limit.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
out=${1:?usage: tools/mame-controllers.sh OUT_DIR [plain|dials]}
mkdir -p "$out/mame"
out=$(cd "$out" && pwd)
command -v sjasmplus >/dev/null 2>&1 || { echo "controllers: sjasmplus isn't installed (it builds the kernel MAME runs)"; exit 1; }
. "$kit/tools/mame/bios.sh"
bios_check || { printf 'controllers: %s\n' "$bios_why"; exit 1; }
script=controllers
case $2 in
    plain) define= ctrl2=0 ;;
    dials) define="-DCONTROLLER2 -DDIALS" ctrl2=1 script=dials ;;
    *) define=-DCONTROLLER2 ctrl2=1 ;;
esac
(cd "$out/mame" && sjasmplus --nologo $define "$kit/sdk/gbcv/kernel/gbkernel.asm" >/dev/null 2>&1)
PC_CTRL2=$ctrl2 SDL_VIDEODRIVER=dummy mame $mame_system ${MAME_ROMPATH:+-rompath "$MAME_ROMPATH"} -cart "$out/mame/gbkernel.bin" \
    -video none -videodriver dummy -window -nomaximize -sound none \
    -nothrottle -skip_gameinfo -seconds_to_run 60 \
    -cfg_directory "$out/mame/cfg" -nvram_directory "$out/mame/nvram" \
    -autoboot_script "$kit/tools/mame/$script.lua" | grep "^$script:" || true
