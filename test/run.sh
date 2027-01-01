#!/bin/sh
# test/run.sh -- everything about the kit that a Mac can check.
#
#   test/run.sh [test ...]         default: the template's plugin and every example
#   test/run.sh --plugin [test ...]  the plugin's own tests (and those named)
#
# For each plugin:
#   1. its own main.c is built for the Mac and run against models of the
#      console, the card, the pads and the PSRAM (test/host/host.c), with a
#      script of inputs; what it showed, played, sent and wrote is checked
#   2. the lists it sent the console are played to the SDK's real Z80
#      kernel in headless MAME (tools/mame-replay.sh), and MAME's picture
#      must be the model's, pixel for pixel
# and for the card examples, on FAT16, FAT32 and exFAT images made by
# tools/mkcard.sh (hdiutil on a Mac), macOS's own fsck and a mount afterwards.
# On Linux, with dosfstools and mtools, the FAT16 and FAT32 cards in an MBR
# (the ones tools/new-plugin.py's tests make) work too: fsck.fat checks
# them and mtools reads the save. exFAT and GPT images need a Mac, and are
# skipped elsewhere. NO_HDIUTIL=1 takes the Linux way on a Mac.
#
# Output in $TMPDIR/parrotcart-test (pictures: */screen.png).
# NO_MAME=1 skips step 2. Step 2 needs mame, sjasmplus and the ColecoVision
# BIOS, coleco.zip (MAME's name for it), which the kit doesn't have. Put
# coleco.zip in a folder of your own and name that folder in MAME_ROMPATH:
#   MAME_ROMPATH=$HOME/mame/roms test/run.sh
# or put it where MAME already looks: the rompath in its mame.ini, or with
# no mame.ini, a roms folder in the folder you run this from. Without it,
# step 2 is skipped and the script says why.
# What this can't check is the cart itself: USB, the real card, the PSRAM
# chip, timing on the bus. docs/testing.md has the console test plan.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
out=${TMPDIR:-/tmp}/parrotcart-test
mkdir -p "$out"
# The tests: each name given to wanted as a command, outside comments (`if
# wanted NAME; then`, `if wanted a || wanted b; then`, `wanted NAME &&`).
# --plugin: the ones in the plugin's part, between "# ---- the plugin in
# src/" and "# ---- the examples ----". A name that isn't a test here would
# run nothing and pass: say so instead.
test_names() {
    grep -v '^[[:space:]]*#' | grep -oE '(^|[;&|{!]|then|do|if)[[:space:]]*wanted[[:space:]]+["'"'"']?[A-Za-z0-9_-]+' |
        sed 's/.*wanted[[:space:]][[:space:]]*["'"'"']*//' | sort -u
}
names=$(test_names < "$0")
plugin_names=$(sed -n '/^# ---- the plugin in src\//,/^# ---- the examples ----/p' "$0" | test_names)
asked=
for want in "$@"; do
    if [ "$want" = --plugin ]; then
        [ -n "$plugin_names" ] || { echo "test/run.sh: --plugin, but the plugin's part has no tests" >&2; exit 2; }
        asked="$asked $plugin_names"; continue
    fi
    printf '%s\n' "$names" | grep -qx -- "$want" || {
        echo "test/run.sh: no test called \"$want\". The tests:" $names >&2
        exit 2
    }
    asked="$asked $want"
done
nl='
'
status=0
have_mame=1
[ -n "$NO_MAME" ] && have_mame=0
command -v mame >/dev/null 2>&1 && command -v sjasmplus >/dev/null 2>&1 || have_mame=0
[ $have_mame = 1 ] || echo "(no MAME step: NO_MAME is set, or mame or sjasmplus isn't installed)"
# is the BIOS where MAME looks? (asked headless, as tools/mame-replay.sh runs MAME)
. "$kit/tools/mame/bios.sh"
if [ $have_mame = 1 ] && ! bios_check; then
    have_mame=0
    echo "(no MAME step, so the lists aren't played to the real kernel:"
    printf '%s\n' "$bios_why" | sed 's/^/  /'
    echo "  docs/testing.md has more.)"
fi

# run NAME DIR [build options] [patterns] -- with PC_* in the environment;
# then the log must match each pattern (grep -E), and must not match a
# pattern that starts with ! ('!psg.* F0': no such line). The build options come
# first, as test/host/build.sh and sim/run.sh take them, for a plugin with
# sources outside DIR: --src PATTERN, --vendor PATTERN (someone else's
# code: no UBSan, no warnings), --include DIR, --define NAME[=V]. (sh keeps
# a function's PC_*=... after it returns: they are cleared, so one run's
# script isn't the next's.)
# A frame plugin whose lists run back to back says so in its CMakeLists.txt
# (parrotcart_frames(TARGET BACK_TO_BACK)), or PC_BACK_TO_BACK=1 here: the
# model and the MAME step then check that the console goes straight from
# one list into the next, instead of failing lists longer than a frame.
# PC_TV=pal, for one run or the whole script, is a PAL console (docs/pal.md):
# the models' TV frame and MAME's machine, which needs colecop.zip as well.
# MAME plays the lists for as long as the run took in the model, so its
# limit is the run's PC_END and a minute more (120 s at the least).
# PC_MAME_SECONDS=N sets it for a run that needs more.
# PC_CLASH_OK=1 allows one failure: three colours in an 8-pixel run, for a
# game drawn in lines that cross, where the console shows two of the three
# (a Lua game's lines(), say). The model's other rules still fail the run,
# and so do a sanitizer's report and a crash. Give it only to the runs
# that need it.
tv_all=${PC_TV:-}
run() {
    run_one "$@"
    if [ -n "$tv_all" ]; then PC_TV=$tv_all; else unset PC_TV; fi
    unset PC_SCRIPT PC_END PC_CARD PC_OPEN PC_ID PC_NO_PSRAM PC_NO_LAUNCH PC_LIGHT_OFF PC_BACK_TO_BACK PC_B2B_T PC_B2B_PSG PC_B2B_END PC_NEED0 PC_NEED1 PC_NEED2 PC_NEED3 PC_MAME_SECONDS PC_CLASH_OK PC_PICO PC_STICK PC_NET_AFTER
}

run_one() {
    name=$1; dir=$2; shift 2
    o=$out/$name
    rm -rf "$o"; mkdir -p "$o"
    printf '%s\n' "$name"
    # the build's options, a line each (so a value keeps its spaces), and no globbing until build.sh
    bopts=
    while [ $# -gt 1 ]; do
        case "$1" in --src|--vendor|--include|--define) bopts="$bopts$1$nl$2$nl"; shift 2 ;; *) break ;; esac
    done
    [ -d "$dir" ] || { echo "  (not here: $dir)"; return 0; }
    set -f; IFS=$nl
    # shellcheck disable=SC2086
    if ! "$kit/test/host/build.sh" "$dir" "$o/run" $bopts 2>"$o/build.log"; then built=0; else built=1; fi
    set +f; IFS=' 	'"$nl"
    if [ $built = 0 ]; then
        echo "  the Mac build FAILED:"; sed 's/^/    /' "$o/build.log" | head -20; status=1
        unset PC_SCRIPT PC_OPEN PC_CARD PC_NO_PSRAM PC_END PC_BACK_TO_BACK PC_B2B_T PC_B2B_PSG PC_B2B_END PC_NEED0 PC_NEED1 PC_NEED2 PC_NEED3 PC_CLASH_OK; return 0
    fi
    if grep -v '^ld: warning' "$o/build.log" | grep -q 'warning:'; then echo "  FAIL: warnings:"; grep 'warning:' "$o/build.log" | sed 's/^/    /' | head; status=1; fi
    if [ -n "${PC_CLASH_OK:-}" ]; then
        code=0
        PC_OUT=$o "$o/run" >"$o/out.txt" 2>&1 || code=$?
        if "$kit/test/clash-only.sh" "$o/out.txt" $code; then
            grep -v 'colour clash\|three colours' "$o/out.txt" | sed 's/ -- FAILED$//' || true
            n=$(grep -c 'colour clash\|three colours' "$o/out.txt" || true)
            [ "$n" = 0 ] || echo "  (PC_CLASH_OK: colour clash allowed, $n lines about it in $o/out.txt)"
        else
            cat "$o/out.txt"; echo "  FAIL: the run failed for more than colour clash"; status=1
        fi
    else
        PC_OUT=$o "$o/run" || status=1
    fi
    # MAME's time for the replay: the run's (PC_END, 3 s by default) and a minute more, 120 s at
    # the least, or PC_MAME_SECONDS
    mame_s=$(( ${PC_END:-3000} / 1000 + 60 )); [ $mame_s -lt 120 ] && mame_s=120
    mame_s=${PC_MAME_SECONDS:-$mame_s}
    # (sh keeps a function's VAR=value prefixes set after it: not into the next run)
    unset PC_SCRIPT PC_OPEN PC_CARD PC_NO_PSRAM PC_END PC_BACK_TO_BACK PC_B2B_T PC_B2B_PSG PC_B2B_END PC_NEED0 PC_NEED1 PC_NEED2 PC_NEED3 PC_CLASH_OK
    log_check "$o/log.txt" "$@" || status=1
    python3 -I "$kit/tools/png256.py" check "$o/screen.png" >/dev/null || { echo "  FAIL: screen.png isn't a 256x192 screenshot"; status=1; }
    if [ $have_mame = 1 ]; then
        if "$kit/tools/mame-replay.sh" "$o/lists.bin" "$o" "$mame_s" >"$o/mame.log" 2>&1 &&
           python3 -I "$kit/tools/png256.py" same "$o/screen.png" "$o/mame-256x192.png" >>"$o/mame.log" 2>&1; then
            echo "  MAME: the real kernel shows the same picture ($(grep -o '[0-9]* of [0-9]* lists run' "$o/mame.log"))"
            if grep -q 'longer than their TV frame' "$o/mame.log" && ! grep -q 'replay: 0 lists took longer' "$o/mame.log"; then
                echo "  FAIL in MAME: $(grep 'longer than' "$o/mame.log")"; status=1
            fi
            if grep -q 'lists back to back' "$o/mame.log"; then
                if grep -q ' 0 of them followed by a wait' "$o/mame.log"; then
                    echo "  MAME: $(grep -o '[0-9]* lists back to back' "$o/mame.log"), none followed by a wait"
                else echo "  FAIL in MAME: $(grep 'back to back' "$o/mame.log" | sed 's/^replay: //')"; status=1; fi
            fi
        else
            echo "  FAIL in MAME:"; tail -3 "$o/mame.log" | sed 's/^/    /'; status=1
        fi
    fi
}

# log_check LOG PATTERN... -- LOG must match each pattern (grep -E), and
# not one that starts with !; 1 if it doesn't, saying why
log_check() (
    log=$1; shift
    ok=0
    for want in "$@"; do
        case $want in
        !*) ! grep -Eq -- "${want#!}" "$log" ||
                { echo "  FAIL: $log has: ${want#!}"; grep -E -- "${want#!}" "$log" | head -3 | sed 's/^/    /'; ok=1; } ;;
        *) grep -Eq -- "$want" "$log" || { echo "  FAIL: nothing in $log matches: $want"; ok=1; } ;;
        esac
    done
    exit $ok
)

wanted() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0 ;; esac; return 1; }
ONLY=$(echo $asked)

# The card helpers leave the caller's variables alone: each runs in a
# subshell, ( ... ), so the names it uses are its own, and a check that
# fails sets status=1 through its exit code.

# a card image: FILESYSTEM:LAYOUT:NAME -> $out/card-NAME.cdr, from a small
# tree, with more folders and files if asked:
#   card SPEC [/FOLDER ...] [FILE=/PATH ...]
# a FILE=/PATH copies FILE (on this computer) to /PATH on the card, making
# its folders: card "MS-DOS FAT32:MBRSPUD:game" "$out/game.rom=/GAMES/Game one.rom".
# FILESYSTEM and LAYOUT are hdiutil's names; tools/mkcard.sh makes it (a
# plugin's own cards too: it gives the volume a name, which hdiutil needs
# when the folder's name is longer than 11 characters)
card() (
    fsname=${1%%:*}; rest=${1#*:}; layout=${rest%%:*}; cname=${rest#*:}
    shift
    tree=$out/tree
    rm -rf "$tree" "$out/card-$cname.cdr"
    mkdir -p "$tree/NOTES" "$tree/PLUGINS"
    for d in "$@"; do
        case $d in
        *=/*) src=${d%%=/*}; dst=/${d#*=/}     # (first: FILE is often a full path)
            [ -f "$src" ] || { echo "  FAIL: card: no file $src"; exit 1; }
            mkdir -p "$tree$(dirname "$dst")"; cp "$src" "$tree$dst" ;;
        /*) mkdir -p "$tree$d" ;;
        *) echo "  FAIL: card: $d is neither /FOLDER nor FILE=/PATH"; exit 1 ;;
        esac
    done
    printf 'Hello from the card.\nThis is the first file.\n' > "$tree/A first file.txt"
    i=1; : > "$tree/NOTES/Long story.txt"
    while [ $i -le 60 ]; do echo "Line $i of a story long enough to scroll, and to wrap around the screen's 30 columns." >> "$tree/NOTES/Long story.txt"; i=$((i + 1)); done
    case $fsname in "MS-DOS FAT16") fs=fat16 ;; "MS-DOS FAT32") fs=fat32 ;; *) fs=exfat ;; esac
    case $layout in GPT*) lay=gpt ;; *) lay=mbr ;; esac
    "$kit/tools/mkcard.sh" "$tree" "$out/card-$cname.cdr" $fs $lay
)

# hdiutil detach, again with -force if the disk is busy (Spotlight, or
# another test's attach at the same moment)
detach() { hdiutil detach -quiet "$1" 2>/dev/null || { sleep 1; hdiutil detach -quiet -force "$1"; }; }

# without hdiutil (Linux): the first partition's byte offset in an MBR image
part_offset() { python3 -I -c 'import struct,sys; d=open(sys.argv[1],"rb").read(512); print(struct.unpack_from("<I", d, 454)[0] * 512 if d[510:512] == b"\x55\xaa" else 0)' "$1"; }
# (NO_HDIUTIL=1: the Linux way on a Mac too, with Homebrew's dosfstools
# and mtools)
have_hdiutil=0
[ -n "${NO_HDIUTIL:-}" ] || ! command -v hdiutil >/dev/null 2>&1 || have_hdiutil=1
# a card spec only a Mac can make (exFAT, or GPT): say so, and skip it
mac_only() {
    [ $have_hdiutil = 0 ] || return 1
    case $1 in ExFAT:*|*:GPT*) echo "  (skipped on this computer: $1 needs a Mac's hdiutil)"; return 0 ;; esac
    return 1
}

# macOS's opinion of an image the plugin wrote to: fsck (card_fsck NAME FS,
# FS as hdiutil names it: "MS-DOS FAT32", ExFAT)
card_fsck() { fsck_card "$@" || status=1; }
fsck_card() (
    cname=$1; fs=$2
    img=$out/card-$cname.cdr
    if [ $have_hdiutil = 0 ]; then
        # (Linux: fsck.fat on a copy of the partition, as it takes no offset)
        case $fs in ExFAT) echo "  FAIL: an exFAT card needs a Mac's hdiutil"; exit 1 ;; esac
        command -v fsck.fat >/dev/null 2>&1 || { echo "  FAIL: no fsck.fat: install dosfstools (and mtools)"; exit 1; }
        off=$(part_offset "$img")
        dd if="$img" of="$out/fsck-$cname.part" bs=512 skip=$((off / 512)) 2>/dev/null
        fsck_ok=1
        fsck.fat -n "$out/fsck-$cname.part" >"$out/fsck-$cname.log" 2>&1 || { echo "  FAIL: fsck.fat"; fsck_ok=0; }
        rm -f "$out/fsck-$cname.part"
        [ $fsck_ok = 1 ] && [ $# = 2 ] && echo "  fsck.fat: clean"
        [ $fsck_ok = 1 ]
        exit
    fi
    dev=$(hdiutil attach -nomount -readonly "$img" | awk '$1 ~ /s[0-9]+$/ {d = $1} END {print d}')
    whole=${dev%s*}
    fsck_ok=1
    case $fs in ExFAT) fsck_exfat -n "$dev" >"$out/fsck-$cname.log" 2>&1 || { echo "  FAIL: fsck_exfat"; fsck_ok=0; } ;;
                *) fsck_msdos -n "$dev" >"$out/fsck-$cname.log" 2>&1 || { echo "  FAIL: fsck_msdos"; fsck_ok=0; } ;; esac
    detach "$whole"
    [ $fsck_ok = 1 ] && [ $# = 2 ] && echo "  macOS: fsck clean"
    [ $fsck_ok = 1 ]
)

# a file from a card image, to check its bytes: card_get NAME /PATH FILE
# copies /PATH on card-NAME.cdr to FILE (a save, a <set>.dip, a <set>.nv),
# and fails if the card hasn't one:
#   card_get game /ARCADE/digdug.dip "$out/digdug.dip" &&
#       python3 -I -c 'import sys; d = open(sys.argv[1], "rb").read(); sys.exit(d[:4] != b"DIPS")' "$out/digdug.dip" ||
#       { echo "  FAIL: no digdug.dip"; status=1; }
card_get() (
    img=$out/card-$1.cdr
    rm -f "$3"
    if [ $have_hdiutil = 1 ]; then
        mnt=$out/mnt-$1
        mkdir -p "$mnt"
        hdiutil attach -quiet -readonly -nobrowse -mountpoint "$mnt" "$img"
        got=0
        [ -f "$mnt$2" ] && cp "$mnt$2" "$3" && got=1
        detach "$mnt"
        [ $got = 1 ]
    else
        # (Linux: mtools copies it out, the partition at its byte offset)
        MTOOLS_SKIP_CHECK=1 mcopy -n -i "$img@@$(part_offset "$img")" "::$2" "$3" 2>/dev/null
    fi
)

# a full card: card_fill NAME fills card-NAME.cdr's free space with
# /FILLER.BIN, so the plugin's next file or folder finds no room
# (cvnet_get_file()'s CVNET_E_FULL, fsro's FS_EFULL). Make the folders the
# plugin needs with card() first: a new folder needs room too. On a Mac
# through hdiutil, on Linux (or NO_HDIUTIL=1) through mtools: FAT16 and
# FAT32 in an MBR there. It says how much room is left (a few K at most,
# where macOS keeps some back)
card_fill() { fill_card "$@" || status=1; }
fill_card() (
    img=$out/card-$1.cdr
    if [ $have_hdiutil = 1 ]; then
        mnt=$out/mnt-$1
        mkdir -p "$mnt"
        hdiutil attach -quiet -nobrowse -mountpoint "$mnt" "$img" || { echo "  FAIL: card_fill: hdiutil attach"; exit 1; }
        dd if=/dev/zero of="$mnt/FILLER.BIN" bs=4096 2>/dev/null || true    # (till the card is full: then it stops)
        sync
        left=$(df -k "$mnt" | awk 'NR == 2 {print $4 * 1024}')
        detach "$mnt"
    else
        off=$(part_offset "$img")
        free() { MTOOLS_SKIP_CHECK=1 mdir -i "$img@@$off" ::/ 2>/dev/null | sed -n 's/ bytes free.*//p' | tr -dc 0-9; }
        n=$(free)
        [ -n "$n" ] || { echo "  FAIL: card_fill: mtools can't read card-$1.cdr"; exit 1; }
        # (the filler's directory entry can take a cluster of its own: a
        # 32K step down at a time till it fits)
        while [ "$n" -gt 0 ]; do
            dd if=/dev/zero of="$out/filler-$1.bin" bs=512 count=$((n / 512)) 2>/dev/null
            MTOOLS_SKIP_CHECK=1 mcopy -o -i "$img@@$off" "$out/filler-$1.bin" ::/FILLER.BIN 2>/dev/null && break
            n=$((n > 32768 ? n - 32768 : 0))
        done
        rm -f "$out/filler-$1.bin"
        left=$(free)
    fi
    echo "  card-$1.cdr filled: ${left:-?} bytes free"
)

# wifi_start NAME [OPTIONS]: a Parrot Wi-Fi adapter for a plugin with NET,
# the adapter's model (test/wifi/README.md: OPTIONS are its own, such as
# --online ParrotNet to start online) listening on $wifi_sock, its log in
# $out/NAME-wifi.log. Give the run PC_NET=$wifi_sock. Runs work in $out
# till wifi_stop, as a socket's path must be short. False, and the test
# failed, when the model doesn't build
wifi_start() {
    if [ -z "${wifi_model:-}" ]; then
        wifi_model=$("$kit/test/wifi/build.sh" "$out/wifi-model/parrotwifi-model" 2>/dev/null) || wifi_model=
    fi
    if [ -z "$wifi_model" ]; then
        echo "$1"; echo "  FAIL: test/wifi/build.sh didn't build the adapter's model"; status=1; return 1
    fi
    wifi_name=$1; shift
    wifi_here=$(pwd)
    cd "$out"
    wifi_sock=wifi.sock
    rm -f "$wifi_sock"
    "$wifi_model" --socket "$wifi_sock" --join-ms 30 --log "$wifi_name-wifi.log" "$@" >/dev/null 2>&1 &
    wifi_pid=$!
    i=0; while [ ! -S "$wifi_sock" ] && [ $i -lt 100 ]; do i=$((i + 1)); sleep 0.05; done
}
wifi_stop() {
    kill "$wifi_pid" 2>/dev/null || true
    wait "$wifi_pid" 2>/dev/null || true
    rm -f "$out/$wifi_sock"
    unset PC_NET
    cd "$wifi_here"
}

# card_fsck, then the save file's bytes: 512 of them, starting with MAGIC,
# a run count at byte 8 (card_check NAME FS RUNS [/PATH/OF.SAV MAGIC]:
# /SDCARD.SAV and PCSAVE1)
card_check() { check_card "$@" || status=1; }
check_card() (
    cname=$1; fs=$2; runs=$3; save=${4:-/SDCARD.SAV}; magic=${5:-PCSAVE1}
    ok=1
    fsck_card "$cname" "$fs" quiet || ok=0
    file=$out/save-$cname.bin
    card_get "$cname" "$save" "$file" || true
    got=$(python3 -I -c 'import struct,sys; d=open(sys.argv[1],"rb").read(); print(len(d), d[:len(sys.argv[2])].decode(), struct.unpack_from("<I", d, 8)[0])' "$file" "$magic" 2>&1) || true
    # (and tools/cardcat.sh, the cart's file system code, must read the same bytes)
    if ! "$kit/tools/cardcat.sh" "$out/card-$cname.cdr" "$save" "$out/cardcat-$cname.bin" || ! cmp -s "$file" "$out/cardcat-$cname.bin"; then
        echo "  FAIL: tools/cardcat.sh doesn't read $save as $([ $have_hdiutil = 1 ] && echo macOS || echo mtools) does"; ok=0
    fi
    if [ "$got" = "512 $magic $runs" ]; then echo "  $([ $have_hdiutil = 1 ] && echo macOS || echo fsck.fat): fsck clean, $save is 512 bytes, run $runs"
    else echo "  FAIL: $save on the card: $got (wanted run $runs)"; ok=0; fi
    [ $ok = 1 ]
)

# card_lua_save NAME /PATH [TEXT] -- card_fsck (a FAT32 card), then a save
# a Lua script wrote with file.save(), at /PATH on card-NAME.cdr
# (tools/lua-save.py reads it), holding TEXT if that's given
card_lua_save() { lua_save_card "$@" || status=1; }
lua_save_card() (
    fsck_card "$1" "MS-DOS FAT32" quiet || exit 1
    file=$out/save-$1.bin
    card_get "$1" "$2" "$file" || { echo "  FAIL: no $2 on the card"; exit 1; }
    got=$(python3 -I "$kit/tools/lua-save.py" "$file" ${3+"$3"}) || { echo "  FAIL: $2 on the card: $got"; exit 1; }
    echo "  fsck clean, and $2 is $got"
)
# card_no_file NAME /PATH -- card_fsck (a FAT32 card), and no /PATH on it
card_no_file() { no_file_card "$@" || status=1; }
no_file_card() (
    fsck_card "$1" "MS-DOS FAT32" quiet || exit 1
    if card_get "$1" "$2" "$out/nofile-$1.bin" 2>/dev/null; then echo "  FAIL: $2 is on the card"; exit 1; fi
    echo "  fsck clean, and no $2 on the card"
)

# test/b2b, made wrong on purpose: the model must fail it with PATTERN
# (b2b_fails NAME LIST_T BLANK_WRITES PATTERN [K]: K, its sound as 100
# writes of K bytes), and MAME see the gaps
b2b_fails() {
    o=$out/$1
    rm -rf "$o"; mkdir -p "$o"
    printf '%s\n' "$1"
    "$kit/test/host/build.sh" "$kit/test/b2b" "$o/run" 2>"$o/build.log" || { echo "  the Mac build FAILED"; status=1; return 0; }
    if PC_OUT=$o PC_END=500 PC_BACK_TO_BACK=1 PC_B2B_T=$2 PC_B2B_VB=$3 PC_B2B_PSG=${5:-0} "$o/run" >"$o/out.txt"; then
        echo "  FAIL: the model passed it"; status=1
    elif grep -q "$4" "$o/out.txt"; then
        echo "  the model fails it, as it should: $(grep -o "$4" "$o/out.txt" | head -1)"
    else
        echo "  FAIL: the model failed it for something else:"; head -3 "$o/out.txt" | sed 's/^/    /'; status=1
    fi
    if [ $have_mame = 1 ] && [ "$3" = 0 ]; then
        "$kit/tools/mame-replay.sh" "$o/lists.bin" "$o" 60 >"$o/mame.log" 2>&1 || true
        if grep -q ' [1-9][0-9]* of them followed by a wait' "$o/mame.log"; then
            echo "  MAME: $(grep -o '[0-9]* of them followed by a wait' "$o/mame.log")"
        else echo "  FAIL in MAME: no wait seen"; tail -3 "$o/mame.log" | sed 's/^/    /'; status=1; fi
    fi
    unset PC_B2B_END
}

# ---- the plugin in src/ (tools/new-plugin.py rewrites this part) ----
if wanted hello; then
    PC_END=3000 PC_SCRIPT="500:joy=up+fire 900:joy= 1200:key=5 1500:key= 2000:joy=fire2 2300:joy=" \
        run hello "$kit/src" 'note "Hello: 3 presses"'
fi
if wanted new-plugin; then
    echo "== new-plugin"
    "$kit/test/newplugin/test.sh" || status=1
fi
# ---- the examples ----
if wanted screen; then
    PC_END=4000 PC_SCRIPT="1000:joy=fire 1200:joy= 2000:snap=moving" run screen "$kit/examples/screen" 'back to the menu'
fi
if wanted sound; then
    PC_END=3000 PC_SCRIPT="300:key=1 600:key= 800:joy=up 900:joy= 1000:key=6 1400:key= 1600:joy=fire 1700:joy=" \
        run sound "$kit/examples/sound" 'sound 26[123]Hz@2 - - noise@15' 'sound 88[0-9]Hz@2 - - noise@15' 'noise control E5 \(white noise, rate 1\)' 'sound - - - noise@0' 'sound - - - noise@14'
    # how loud, as tools/loudness.sh measures a run: its sound.bin through the
    # real kernel in MAME, or worked out without MAME (docs/testing.md, "How loud")
    if NO_MAME=$([ $have_mame = 1 ] || echo 1) "$kit/tools/loudness.sh" "$out/sound" >"$out/sound/loudness.txt" 2>&1; then
        how=$(grep -q 'plugin.wav: rms' "$out/sound/loudness.txt" && echo "MAME's recording" || echo "worked out")
        echo "  how loud: $(grep -o 'rms [-0-9.]*' "$out/sound/loudness.txt" | tail -1) dBFS ($how), as loud as a cartridge"
    else
        echo "  FAIL: tools/loudness.sh:"; sed 's/^/    /' "$out/sound/loudness.txt"; status=1
    fi
fi
if wanted usb-gamepad; then
    PC_END=1000 run usb-gamepad-none "$kit/examples/usb-gamepad" 'usb: the port is a host'
    PC_END=2500 PC_SCRIPT="500:pad=south+l+up 800:lstick=1500,-900 900:rstick=-2048,2047 1500:pad=east+plus" \
        run usb-gamepad "$kit/examples/usb-gamepad" 'usb: the port is a host'
fi
if wanted usb-keyboard-mouse; then
    # H E L L O, Enter, shift-1 would need mods: O K, a backspace, and the mouse down and right with its left button
    PC_END=2500 PC_SCRIPT="300:keydown=0B 320:keyup=0B 340:keydown=08 360:keyup=08 380:keydown=0F 400:keyup=0F 420:keydown=0F 440:keyup=0F 460:keydown=12 480:keyup=12 500:keydown=28 520:keyup=28 540:keydown=12 560:keydown=0E 580:keydown=1B 600:keydown=2A 1000:mouse=60,30,1" \
        run usb-keyboard-mouse "$kit/examples/usb-keyboard-mouse" 'usb: the port is a host'
fi
if wanted usb-midi-out; then
    PC_END=2500 PC_SCRIPT="300:key=1 600:key=3 900:key= 1200:key=8 1500:key=" \
        run usb-midi-out "$kit/examples/usb-midi-out" 'midi 90 3C 64' 'midi 80 3C 00' 'midi 90 40 64' 'midi 80 40 00' 'midi 90 48 64' 'midi 80 48 00'
    PC_END=1000 PC_SCRIPT="0:computer=0" run usb-midi-out-alone "$kit/examples/usb-midi-out" 'the port is a MIDI device'
fi
if wanted sd-card; then
    PC_END=1500 run sd-card-nocard "$kit/examples/sd-card" 'back to the menu'
    for spec in "MS-DOS FAT16:MBRSPUD:fat16" "MS-DOS FAT32:GPTSPUD:fat32" "ExFAT:MBRSPUD:exfat"; do
        cname=${spec##*:}
        mac_only "$spec" && continue
        card "$spec"
        for n in 1 2 3; do
            PC_CARD=$out/card-$cname.cdr PC_END=2500 run "sd-card-$cname-$n" "$kit/examples/sd-card" "note \"SD card example: run $n\""
        done
        card_check "$cname" "${spec%%:*}" 3
    done
fi
if wanted open-file; then
    PC_END=1000 run open-file-none "$kit/examples/open-file" 'back to the menu'
    for spec in "MS-DOS FAT32:MBRSPUD:fat32" "ExFAT:GPTSPUD:exfat"; do
        cname=${spec##*:}
        mac_only "$spec" && continue
        # (and a file of this computer's, added to the card: card's FILE=/PATH)
        printf 'Brought from elsewhere.\n' > "$out/elsewhere.txt"
        card "$spec" "$out/elsewhere.txt=/FROM/Elsewhere file.txt" || { status=1; continue; }
        PC_CARD=$out/card-$cname.cdr PC_OPEN="/A first file.txt" PC_END=2000 \
            run "open-file-$cname-short" "$kit/examples/open-file" 'note "Read A first file.txt"'
        PC_CARD=$out/card-$cname.cdr PC_OPEN="/FROM/Elsewhere file.txt" PC_END=2000 \
            run "open-file-$cname-added" "$kit/examples/open-file" 'note "Read Elsewhere file.txt"'
        PC_CARD=$out/card-$cname.cdr PC_OPEN="/NOTES/Long story.txt" PC_END=3000 PC_SCRIPT="1500:joy=down 1600:joy= 1700:joy=down+fire 1800:joy=" \
            run "open-file-$cname-long" "$kit/examples/open-file" 'note "Read Long story.txt"'
    done
fi
if wanted frames; then
    PC_END=5000 PC_SCRIPT="1000:snap=early 2000:joy=left 2100:joy= 3000:joy=up 3100:joy=" \
        run frames "$kit/examples/frames" 'psg 8E 0F 92 A0 00 BF C0 00 DF FF' 'psg 8E 0F 9F A0 00 BF C0 00 DF FF'
fi
# back to the menu from the controllers (cvhome.h): both fire buttons and *
# held 2 s with either kernel, and a USB pad's Select and Start; held 1.5 s
# and let go, it doesn't
if wanted home; then
    PC_END=6000 PC_SCRIPT="1000:joy=fire+fire2 1000:key=*" \
        run home-screen "$kit/examples/screen" 'both fire buttons and \* held for 2 s' 'the controllers: back to the menu'
    PC_END=6000 PC_SCRIPT="1000:joy=fire+fire2 1000:key=*" \
        run home-frames "$kit/examples/frames" 'both fire buttons and \* held for 2 s' 'the controllers: back to the menu'
    PC_END=6000 PC_SCRIPT="500:pad=minus+plus" \
        run home-pad "$kit/examples/usb-gamepad" "a USB pad's Select and Start held for 2 s" 'the controllers: back to the menu'
    PC_END=5000 PC_SCRIPT="1000:joy=fire+fire2 1000:key=* 2500:key= 3000:key=* 4500:key=" \
        run home-short "$kit/examples/frames" '^ *5000 RESET: back to the menu'
fi
# controller 2 (CONTROLLER2, cvf_input2()) and USB pad 1's two sticks; then in
# MAME, every switch of both controllers through the frame kernel's reports,
# with CONTROLLER2 and without it (tools/mame-controllers.sh)
if wanted samples; then
    # keypad 6 (440 Hz) and fire (the drum) as samples, the lists back to back
    PC_END=3000 PC_SCRIPT="300:key=6 500:key= 1500:joy=fire 1600:joy=" \
        run samples "$kit/examples/samples" 'psg 90 BB D8 81 00 A1 00 C1 00 FF' 'lists back to back, .* 0 run again'
fi
if wanted back-to-back; then
    # the models' checks on lists that run back to back (test/b2b/main.c):
    # long enough passes; short of a frame, or with video writes in the
    # blank part, fails, and MAME sees the short one's gaps too. With 510
    # sound bytes a list (b2b-psg-*), MAME runs it 510 cycles under the
    # header's count: 59,700 is then short, and the model must say so as
    # MAME does; 59,900 is long enough in both
    # (on a PAL console the ones that must pass end with 3)
    e= && [ "$tv_all" = pal ] && e=3
    PC_B2B_END=$e PC_BACK_TO_BACK=1 PC_END=500 run b2b-long "$kit/test/b2b" '30 lists back to back'
    b2b_fails b2b-short 59200 0 'less than a frame: the console waits'
    PC_B2B_END=$e b2b_fails b2b-blank 59700 1 'video RAM in its blank part'
    b2b_fails b2b-psg-short 59700 0 'less than a frame: the console waits' 5
    PC_B2B_END=$e PC_BACK_TO_BACK=1 PC_END=500 PC_B2B_T=59900 PC_B2B_PSG=5 run b2b-psg-long "$kit/test/b2b" '30 lists back to back'
fi
# a PAL console (PC_TV=pal: docs/pal.md): plain lists, one a frame; lists
# back to back, which must end with 3 (with 0 the model fails them and MAME
# sees a gap after each one); the TV's frame as the SDK measures it, and an
# emulator's frames paced by it (test/tv)
if wanted pal; then
    pal_mame=$have_mame
    if [ $have_mame = 1 ] && ! (PC_TV=pal; . "$kit/tools/mame/bios.sh"; bios_check); then
        have_mame=0
        echo "(no MAME step for the PAL console: it has a BIOS of its own, colecop.zip. docs/pal.md)"
    fi
    PC_TV=pal PC_END=5000 PC_SCRIPT="1000:snap=early 2000:joy=left 2100:joy= 3000:joy=up 3100:joy=" \
        run pal-frames "$kit/examples/frames" 'psg 8E 0F 92 A0 00 BF C0 00 DF FF' 'back to the menu'
    PC_TV=pal PC_END=3000 PC_SCRIPT="300:key=6 500:key= 1500:joy=fire 1600:joy=" \
        run pal-samples "$kit/examples/samples" 'psg 90 BB D8 81 00 A1 00 C1 00 FF' 'lists back to back, .* 0 run again'
    PC_TV=pal PC_B2B_END=3 PC_BACK_TO_BACK=1 PC_END=500 run pal-b2b "$kit/test/b2b" '30 lists back to back.* 0 run again'
    PC_TV=pal b2b_fails pal-b2b-waits 59700 0 'ends with 0: a PAL console waits'
    if [ -n "$tv_all" ]; then PC_TV=$tv_all; else unset PC_TV; fi
    PC_TV=pal PC_END=5000 run pal-tv "$kit/test/tv" 'the TV: PAL, 71364 T' 'note "PAL: 19[0-9] lists 2(38|39|40) frames, 2"'
    PC_TV=ntsc PC_END=5000 run ntsc-tv "$kit/test/tv" 'the TV: NTSC, 59736 T' 'note "NTSC: 23[0-9] lists 23[0-9] frames, 1"'
    have_mame=$pal_mame
fi
if wanted release-check; then
    # check-release.py's bus loop check: the call to parrotcart_frames()
    # isn't enough, since an older kit's had the one-sample loop. A copy of
    # the kit whose parrotcart_frames() doesn't call cvframes_serve2() must
    # fail, and the kit's own must pass
    o=$out/release-check
    rm -rf "$o"; mkdir -p "$o/cmake"
    echo release-check
    printf 'parrotcart_frames(game)\n' > "$o/CMakeLists.txt"
    sed '/cvframes_serve2(${TARGET})/d' "$kit/cmake/parrotcart.cmake" > "$o/cmake/parrotcart.cmake"
    check=$kit/.claude/skills/parrot-cart-plugin/scripts/check-release.py
    if python3 -I "$check" --no-github "$o" | grep -q '^FAIL  an old copy of the kit'; then
        echo "  an old kit's parrotcart_frames(), the one-sample loop: it fails, as it should"
    else echo "  FAIL: check-release.py passed an old kit's parrotcart_frames()"; status=1; fi
    cp "$kit/cmake/parrotcart.cmake" "$o/cmake/parrotcart.cmake"
    if python3 -I "$check" --no-github "$o" | grep -q '^ok    the frame lists are served by the two-sample bus loop'; then
        echo "  the kit's own: the two-sample loop"
    else echo "  FAIL: check-release.py didn't pass the kit's own parrotcart_frames()"; status=1; fi
    # the quiet layout (each list at $9000, in the kernel's own 8K): the
    # kit's own sdk/ passes; a build with the lists at $C000 fails, and so
    # does an sdk/ whose kernel still takes them there
    mkdir -p "$o/sdk/gbcv/kernel" "$o/sdk/firmware/revc/sdk" "$o/build"
    cp "$kit/sdk/gbcv/kernel/gbkernel.asm" "$o/sdk/gbcv/kernel/"
    cp "$kit/sdk/firmware/revc/sdk/cvfserve.S" "$kit/sdk/firmware/revc/sdk/cvframes.h" \
       "$kit/sdk/firmware/revc/sdk/cvplugin.cmake" "$o/sdk/firmware/revc/sdk/"
    if python3 -I "$check" --no-github "$o" | grep -q '^ok    the frame kernel takes its lists at \$9000'; then
        echo "  the kit's own sdk/: the lists at \$9000"
    else echo "  FAIL: check-release.py didn't pass the kit's own sdk/ (the lists at \$9000)"; status=1; fi
    # the bytes an old build has: the kernel's LD HL,$C000 and LOOKUP on A14
    printf '\366\360\157\176\041\000\300\100\363\000\042\072\100\142\104\103\010' > "$o/build/game.elf"
    if python3 -I "$check" --no-github "$o" | grep -q '^FAIL  build/game.elf: the frame kernel takes its list at \$C000 and core 1 picks the bank by A14'; then
        echo "  a build with the lists at \$C000: it fails, as it should"
    else echo "  FAIL: check-release.py passed a build with the lists at \$C000"; status=1; fi
    rm -f "$o/build/game.elf"
    sed 's/^LIST            EQU     0x9000/LIST            EQU     0xC000/' "$kit/sdk/gbcv/kernel/gbkernel.asm" > "$o/sdk/gbcv/kernel/gbkernel.asm"
    if python3 -I "$check" --no-github "$o" | grep -q '^FAIL  sdk/ is from before the quiet layout'; then
        echo "  an sdk/ with the lists at \$C000: it fails, as it should"
    else echo "  FAIL: check-release.py passed an sdk/ with the lists at \$C000"; status=1; fi
    rm -rf "$o/sdk" "$o/build"
    # a kernel of the plugin's own (as Dragon's Lair has) that reads its list
    # at $C000: the quiet bus loop serves the kernel's bank there
    mkdir -p "$o/src"
    printf '                ORG     0x8000\nWINDOW          EQU     0xC000\n' > "$o/src/kernel.asm"
    if python3 -I "$check" --no-github "$o" | grep -q "^FAIL  src/kernel.asm: a kernel of the plugin's own that reads \$C000"; then
        echo "  a kernel of its own with its list at \$C000: it fails, as it should"
    else echo "  FAIL: check-release.py passed a kernel of the plugin's own with its list at \$C000"; status=1; fi
    rm -rf "$o/src"
    # the screen kernel's quiet layout (its mailbox at $8F00, its lists at
    # $9000, in its own 8K): the kit's own sdk/ passes, and a build with it;
    # an sdk/ with the mailbox at $FF00 fails, and so do a plugin's own copy
    # of core 1's report window from before it and a build with the old map
    printf 'parrotcart_screen(game)\n' > "$o/CMakeLists.txt"
    mkdir -p "$o/sdk/firmware/revc/midihello" "$o/sdk/firmware/revc/sdk" "$o/build"
    cp "$kit/sdk/firmware/revc/midihello/midihello.asm" "$kit/sdk/firmware/revc/midihello/mailbox.h" "$o/sdk/firmware/revc/midihello/"
    cp "$kit/sdk/firmware/revc/sdk/cvkernel.c" "$kit/sdk/firmware/revc/sdk/cvscreen.h" "$o/sdk/firmware/revc/sdk/"
    if python3 -I "$check" --no-github "$o" | grep -q '^ok    the screen kernel reads its mailbox at \$8F00 and its lists at \$9000'; then
        echo "  the kit's own sdk/: the screen kernel's mailbox at \$8F00, its lists at \$9000"
    else echo "  FAIL: check-release.py didn't pass the kit's own sdk/ (the screen kernel's quiet layout)"; status=1; fi
    # a build: the kernel's 32K as bin2h_revc.py permutes it for the cart's
    # pins, with its header, its sound routine and run_list's LD HL,LIST
    screen_build() {           # screen_build MAILBOX_HI LIST_HI: build/game.elf
        python3 -I -c '
import sys
sys.path.insert(0, sys.argv[1])
import bin2h_revc
img = bytearray(0x8000)
img[0:2] = b"\x55\xaa"
img[0x21:0x24] = b"\xc3\x00\x81"
mb, lst = int(sys.argv[2], 16), int(sys.argv[3], 16)
img[0x100:0x108] = bytes([0x3a, 0x00, mb, 0x21, 0x02, 0x70, 0xbe, 0xc8])
img[0x120:0x125] = bytes([0x21, 0x00, lst, 0xe5, 0xcd])
open(sys.argv[4], "wb").write(b"\x7fELF" + bytes(60) + bin2h_revc.build(bytes(img)) + bytes(16))' \
            "$kit/sdk/firmware/revc" "$1" "$2" "$o/build/game.elf"
    }
    screen_build 8F 90
    if python3 -I "$check" --no-github "$o" | grep -q '^ok    the screen kernel reads its mailbox at \$8F00 and its lists at \$9000, in its own 8K (game.elf)'; then
        echo "  a build with the quiet screen kernel: it passes"
    else echo "  FAIL: check-release.py didn't pass a build with the quiet screen kernel"; status=1; fi
    screen_build FF A0
    if python3 -I "$check" --no-github "$o" | grep -q '^FAIL  build/game.elf: the screen kernel.s mailbox at \$FF00 and its list at \$A000'; then
        echo "  a build with the mailbox at \$FF00, the lists at \$A000: it fails, as it should"
    else echo "  FAIL: check-release.py passed a build with the old screen kernel"; status=1; fi
    rm -rf "$o/build"
    mkdir -p "$o/src"
    printf '    win_val = 0;\n    for (uint l = 7; l < 15; l++) win_val |= 1u << line_gpio[l];\n' > "$o/src/loop.c"
    if python3 -I "$check" --no-github "$o" | grep -q "^FAIL  src/loop.c (core 1's report window at \$FF80)"; then
        echo "  a plugin's own report window at \$FF80: it fails, as it should"
    else echo "  FAIL: check-release.py passed a plugin's own report window at \$FF80"; status=1; fi
    rm -rf "$o/src"
    sed 's/^SND_SEQ         EQU     0x8F00/SND_SEQ         EQU     0xFF00/' "$kit/sdk/firmware/revc/midihello/midihello.asm" \
        > "$o/sdk/firmware/revc/midihello/midihello.asm"
    if python3 -I "$check" --no-github "$o" | grep -q '^FAIL  sdk/ is from before the screen kernel.s quiet layout'; then
        echo "  an sdk/ with the screen kernel's mailbox at \$FF00: it fails, as it should"
    else echo "  FAIL: check-release.py passed an sdk/ with the screen kernel's mailbox at \$FF00"; status=1; fi
    rm -rf "$o/sdk"
    printf 'parrotcart_frames(game)\n' > "$o/CMakeLists.txt"
    # a workflow that runs a test test/run.sh doesn't have (the Build check
    # goes red), and a README that names a game's owner
    mkdir -p "$o/.github/workflows" "$o/test"
    printf '      - run: NO_MAME=1 test/run.sh game game-usb\n' > "$o/.github/workflows/build.yml"
    printf 'if %s game; then\n    :\nfi\n' wanted > "$o/test/run.sh"
    printf '# Game\n\nGalaga is a trademark of Namco. The game is Namco'"'"'s.\n' > "$o/README.md"
    r=$(python3 -I "$check" --no-github "$o") || true
    if printf '%s\n' "$r" | grep -q "^FAIL  the workflows run tests test/run.sh doesn't have: game-usb" &&
       printf '%s\n' "$r" | grep -q '^FAIL  README.md names Namco as an owner ("trademark of Namco")' &&
       printf '%s\n' "$r" | grep -q '^FAIL  README.md names Namco as an owner ("is Namco'"'"'s")'; then
        echo "  a workflow's unknown test, and an owner named: they fail, as they should"
    else echo "  FAIL: check-release.py passed an unknown test or an owner named:"; printf '%s\n' "$r" | sed 's/^/    /'; status=1; fi
    printf '# Game\n\nGalaga is a trademark of its owner. This plugin isn'"'"'t made or approved by them.\n' > "$o/README.md"
    printf '      - run: NO_MAME=1 test/run.sh game\n' > "$o/.github/workflows/build.yml"
    r=$(python3 -I "$check" --no-github "$o") || true
    if printf '%s\n' "$r" | grep -q '^ok    the trademark lines name no owner' &&
       printf '%s\n' "$r" | grep -q "^ok    the workflows' tests are all in test/run.sh (game)"; then
        echo "  the standard trademark line, and the workflow's tests: they pass"
    else echo "  FAIL: check-release.py didn't pass the standard trademark line or the workflow:"; printf '%s\n' "$r" | sed 's/^/    /'; status=1; fi
    # --plugin in a workflow: the tests in test/run.sh's plugin part, however
    # they're written (`if wanted a || wanted b`, indented)
    w=wanted
    printf '# ---- the plugin in src/ ----\nif %s game || %s game-two; then\n    if %s game-two; then :; fi\nfi\n# ---- the examples ----\n' \
        $w $w $w > "$o/test/run.sh"
    printf '      - run: NO_MAME=1 test/run.sh --plugin\n' > "$o/.github/workflows/build.yml"
    r=$(python3 -I "$check" --no-github "$o") || true
    if printf '%s\n' "$r" | grep -q "^ok    the workflows' tests are all in test/run.sh (game game-two)"; then
        echo "  --plugin, and tests not on a plain if-wanted line: found"
    else echo "  FAIL: check-release.py didn't read --plugin or the tests:"; printf '%s\n' "$r" | sed 's/^/    /'; status=1; fi
    printf '# ---- the plugin in src/ ----\n# ---- the examples ----\n' > "$o/test/run.sh"
    r=$(python3 -I "$check" --no-github "$o") || true
    if printf '%s\n' "$r" | grep -q "^FAIL  the workflows run test/run.sh --plugin, but test/run.sh's plugin part"; then
        echo "  --plugin with no tests in the plugin's part: it fails, as it should"
    else echo "  FAIL: check-release.py passed --plugin with no plugin tests:"; printf '%s\n' "$r" | sed 's/^/    /'; status=1; fi
    # NEEDS after FILE_ICON (and ROOM after README): each key's words are its
    # own, so the icon is checked, not "icon.txt /BIOS/game.rom"
    cp "$kit/src/icon.txt" "$o/icon.txt"
    printf 'cvcart_plugin(game ID dev.game NAME "Game" VERSION 1.0.0 BY "Dev" OPENS .gam\n    FILE_ICON icon.txt NEEDS /BIOS/game.rom /BIOS/two.rom README README.md ROOM 4096)\nparrotcart_frames(game)\n' > "$o/CMakeLists.txt"
    r=$(python3 -I "$check" --no-github "$o") || true
    if printf '%s\n' "$r" | grep -q '^ok    FILE_ICON icon.txt' &&
       printf '%s\n' "$r" | grep -q '^ok    NEEDS /BIOS/game.rom /BIOS/two.rom'; then
        echo "  NEEDS after FILE_ICON: both read right"
    else echo "  FAIL: check-release.py misread NEEDS after FILE_ICON:"; printf '%s\n' "$r" | sed 's/^/    /'; status=1; fi
    printf 'parrotcart_frames(game)\n' > "$o/CMakeLists.txt"
fi
if wanted clash-ok; then
    # PC_CLASH_OK: a run whose only failure is colour clash passes
    # (lua/test/scripts/clash.lua, as a Lua app), and test/clash-only.sh,
    # which decides it, still fails every other failure
    "$kit/test/lua-app.sh" "$out/clash-ok-app" "$kit/lua/test/scripts/clash.lua"
    PC_CLASH_OK=1 PC_END=1500 run clash-ok "$out/clash-ok-app" '!lua:[0-9]+:'
    if [ -f "$o/out.txt" ] && grep -q 'three colours' "$o/out.txt"; then echo "  the clash was there, and allowed"
    else echo "  FAIL: the run had no colour clash to allow"; status=1; fi
    c=$out/clash-ok/cases
    clash='FAIL at 100 ms: 2 8-pixel runs were drawn with three colours or more: the console shows two'
    printf '%s\n' "$clash" > "$c-clash.txt"
    printf '%s\nFAIL at 200 ms: a list was sent before the last was taken\n' "$clash" > "$c-other.txt"
    printf '%s\n==1==ERROR: AddressSanitizer: heap-buffer-overflow\n' "$clash" > "$c-asan.txt"
    printf 'all well\n' > "$c-none.txt"
    clash_case() {      # clash_case CASE STATUS WANT
        got=0; "$kit/test/clash-only.sh" "$c-$1.txt" "$2" || got=1
        [ $got = "$3" ] || { echo "  FAIL: test/clash-only.sh, $1 with status $2, says $got"; status=1; }
    }
    clash_case clash 1 0; clash_case none 0 0; clash_case other 1 1; clash_case asan 1 1
    clash_case clash 134 1; clash_case none 1 1
    echo "  test/clash-only.sh: clash alone passes; another FAIL, a sanitizer or a crash fails"
fi
if wanted arcade; then
    # lib/arcade as an arcade plugin uses it (test/arcade/main.c): three
    # made-up ROMs (bytes by a formula, the plugin's own) from a zip and a
    # file in the plugin's folder on the card, a picture drawn 8 pixels at a time, a tone as
    # samples in lists back to back, the coin; then, with a ROM short, the
    # screen that says which are missing. MAME checks the lists as usual.
    tree=$out/arcade-tree
    rm -rf "$tree"; mkdir -p "$tree/ARCTEST"
    # (two in /ARCTEST.ZIP under other names, deflated; one in /ARCTEST)
    python3 -I -c '
import sys, zipfile
d = sys.argv[1]
with zipfile.ZipFile(d + "/ARCTEST.ZIP", "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("one", bytes(((i * 7) ^ (i >> 3)) & 255 for i in range(256)))
    z.writestr("two", bytes((i * 13 + 1) & 255 for i in range(64)))
open(d + "/ARCTEST/c.3", "wb").write(bytes(0xA0 + i for i in range(16)))' "$tree"
    "$kit/tools/mkcard.sh" "$tree" "$out/arcade.cdr" fat32 >/dev/null
    PC_BACK_TO_BACK=1 PC_END=3000 PC_CARD=$out/arcade.cdr PC_SCRIPT="1000:key=* 1100:key=" \
        run arcade "$kit/test/arcade" --src '../../lib/arcade/arc*.c' \
        'note "ARC 3 ROMs 1 coin [0-9]+/s 0 late' 'lists back to back, .* 0 run again'
    # stopping now and then (ARC_TEST_SLOW): the lists the console ran
    # again, by arcrun.h's count in the note and by the model's
    PC_BACK_TO_BACK=1 PC_END=3000 PC_CARD=$out/arcade.cdr \
        run arcade-late "$kit/test/arcade" --src '../../lib/arcade/arc*.c' --define ARC_TEST_SLOW 'note "ARC 3 ROMs 0 coins'
    late=$(sed -n 's/.*note "ARC .* \([0-9][0-9]*\) late".*/\1/p' "$out/arcade-late/log.txt" | tail -1)
    again=$(sed -n 's/.* \([0-9][0-9]*\) run again.*/\1/p' "$out/arcade-late/log.txt" | tail -1)
    if [ -n "$late" ] && [ "$late" = "$again" ] && [ "$late" -gt 0 ]; then echo "  the note's count is the model's: $late late"
    else echo "  FAIL: the note says ${late:-nothing} late, the model ${again:-nothing} run again"; status=1; fi
    # with lib/arcade's heal (ARC_TEST_HEAL): in MAME, a VDP broken as a
    # misread byte breaks it, and lists run again, must come right
    # (tools/mame-heal.sh)
    PC_BACK_TO_BACK=1 PC_END=30000 PC_CARD=$out/arcade.cdr \
        run arcade-heal "$kit/test/arcade" --src '../../lib/arcade/arc*.c' --define ARC_TEST_HEAL 'note "ARC 3 ROMs 0 coins'
    if [ $have_mame = 1 ]; then
        if "$kit/tools/mame-heal.sh" "$out/arcade-heal/lists.bin" "$out/arcade-heal/heal" >"$out/arcade-heal/heal.log" 2>&1; then
            echo "  MAME: $(tail -1 "$out/arcade-heal/heal.log" | sed 's/^heal: //')"
        else
            echo "  FAIL in MAME (tools/mame-heal.sh):"; sed 's/^/    /' "$out/arcade-heal/heal.log"; status=1
        fi
    fi
    rm "$tree/ARCTEST/c.3"
    "$kit/tools/mkcard.sh" "$tree" "$out/arcade-short.cdr" fat32 >/dev/null
    PC_END=1000 PC_CARD=$out/arcade-short.cdr run arcade-missing "$kit/test/arcade" --src '../../lib/arcade/arc*.c' \
        'note "ARC: 1 of 3 ROMs missing: c.3"' '!cvsd_need_bad'
    # the set where the menu found it (PC_NEED0) and the rest of its folder;
    # without, its default path's folder; a set the ROMs aren't all in, said
    # to the menu (cvsd_need_bad)
    tree=$out/arcade-need-tree
    rm -rf "$tree"; mkdir -p "$tree/MAME/roms" "$tree/ARCADE" "$tree/WRONG"
    python3 -I -c '
import sys, zipfile
d = sys.argv[1]
for at in ("MAME/roms", "ARCADE", "WRONG"):
    with zipfile.ZipFile(d + "/" + at + "/arctest.zip", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("one", bytes(((i * 7) ^ (i >> 3)) & 255 for i in range(256)))
        z.writestr("two", bytes((i * 13 + 1) & 255 for i in range(64)))
for at in ("MAME/roms", "ARCADE"):
    open(d + "/" + at + "/c.3", "wb").write(bytes(0xA0 + i for i in range(16)))' "$tree"
    "$kit/tools/mkcard.sh" "$tree" "$out/arcade-need.cdr" fat32 >/dev/null
    PC_BACK_TO_BACK=1 PC_END=2000 PC_CARD=$out/arcade-need.cdr PC_NEED0=/MAME/roms/arctest.zip \
        run arcade-need "$kit/test/arcade" --src '../../lib/arcade/arc*.c' 'note "ARC 3 ROMs'
    PC_BACK_TO_BACK=1 PC_END=2000 PC_CARD=$out/arcade-need.cdr \
        run arcade-need-default "$kit/test/arcade" --src '../../lib/arcade/arc*.c' 'note "ARC 3 ROMs'
    PC_BACK_TO_BACK=1 PC_END=1000 PC_CARD=$out/arcade-need.cdr PC_NEED0=/WRONG/arctest.zip \
        run arcade-need-wrong "$kit/test/arcade" --src '../../lib/arcade/arc*.c' \
        'note "ARC: 1 of 3 ROMs missing: c.3"' 'cvsd_need_bad\(0\): /WRONG/arctest.zip'
fi
if wanted two-controllers; then
    PC_END=3000 PC_SCRIPT="$(cat "$kit/examples/two-controllers/test.script")" \
        run two-controllers "$kit/examples/two-controllers" 'note "C1 JE F2 K3, C2 J3 F1 K6"' 'note "C1 JF F3 KF, C2 JF F3 KF"'
    if [ $have_mame = 1 ]; then
        for k in controller2 plain; do
            r=$("$kit/tools/mame-controllers.sh" "$out/two-controllers/$k" $k 2>&1 | tail -2)
            case $r in *"controllers: ok"*) echo "  MAME, the kernel's reports ($k): $(echo "$r" | head -1 | sed 's/^controllers: //')" ;;
                *) echo "  FAIL in MAME, the kernel's reports ($k):"; echo "$r" | sed 's/^/    /'; status=1 ;; esac
        done
        # the kernel with DIALS, and MAME's Super Action Controllers turned
        r=$("$kit/tools/mame-controllers.sh" "$out/two-controllers/dials" dials 2>&1)
        case $r in *"dials: ok"*) echo "  MAME, the dials: $(echo "$r" | grep -c counted) turns and buttons right, $(echo "$r" | grep 'video RAM' | sed 's/^dials: video RAM: //')" ;;
            *) echo "  FAIL in MAME, the dials:"; echo "$r" | sed 's/^/    /'; status=1 ;; esac
    fi
fi
if wanted psram; then
    PC_END=60000 run psram "$kit/examples/psram" 'note "PSRAM example: 8 MB right"'
    PC_NO_PSRAM=1 PC_END=1000 run psram-missing "$kit/examples/psram" 'note "PSRAM example: no PSRAM"'
fi
# the picture itself (test/host/tms9918.c): every VDP mode and the sprite
# rules, against MAME's own TMS9928A (test/vdp/main.c has the cases)
if wanted vdp; then
    for k in 1 2 3 4 5 6; do
        PC_END=1500 PC_SCRIPT="100:key=$k" run "vdp-$k" "$kit/test/vdp" 'note "VDP test"'
    done
fi
# the SDK's USB features, all on (test/usb/main.c writes each input to its
# note): a keyboard, a mouse and two pads on a hub, a MIDI keyboard's notes
# sent back to it; then as a MIDI device on a computer
if wanted usb; then
    PC_END=3000 PC_SCRIPT="$(cat "$kit/test/usb/host.script")" run usb-host "$kit/test/usb" \
        'note "usb HOST"' 'note "key E1 dn 00 m02"' 'note "key 04 dn 41 m02"' 'note "key 04 up 41 m02"' 'note "key 28 dn 0D m00"' \
        'note "mouse 40,20 w1 b1"' 'note "mouse -300,5 w-2 b0"' 'note "pad1 SWITCH PRO 00000110"' 'note "pad1 at 1500,-900 0,0"' \
        'note "pad2 HID PAD 00000020"' 'note "pad2 at 0,0 -2048,2047"' 'note "pad2 OFF' 'midi 90 3C 64 \(to the MIDI device\)' \
        'note "joy 11 key 5"'
    # (no SysEx comes in: the cart passes none in)
    PC_END=2000 PC_SCRIPT="$(cat "$kit/test/usb/device.script")" run usb-device "$kit/test/usb" \
        'note "usb ON A COMPUTER"' ' midi 90 3C 64$' ' midi 80 3C 00$' ' midi C0 05$' '!note "midi F0'
    # (and run's patterns themselves, on that log: a ! one that matches fails)
    if log_check "$out/usb-device/log.txt" '!midi 90 3C 64' >/dev/null || ! log_check "$out/usb-device/log.txt" '!midi F0' 'midi C0'; then
        echo "  FAIL: run's ! patterns: one that matches passed, or one that doesn't failed"; status=1
    fi
    # type=: text on a US keyboard, Shift where it's needed; and the launch
    # block as CVL_BLOCK, with the menu's Light setting off
    PC_END=2500 PC_LIGHT_OFF=1 PC_SCRIPT='0:computer=0 1600:type=Ab\s1!\r' run usb-type "$kit/test/usb" \
        'note "light off"' 'note "key E1 dn 00 m02"' 'note "key 04 dn 41 m02"' 'note "key 05 dn 62 m00"' 'note "key 2C dn 20 m00"' \
        'note "key 1E dn 31 m00"' 'note "key 1E dn 21 m02"' 'note "key 28 dn 0D m00"' 'note "key 28 up 0D m00"'
    # a script's mistakes stop the run and say what's wrong: a keypad key
    # that isn't one, a pad that isn't a kind, words out of time order
    mkdir -p "$out/usb-bad"
    for bad in '100:key=z' '100:key2=12' '100:padkind=snes' '500:key=1 400:key=2' '100:type=a 120:type=b'; do
        if PC_OUT=$out/usb-bad PC_END=1000 PC_SCRIPT=$bad "$out/usb-host/run" >"$out/usb-bad/out.txt" 2>&1; then
            echo "  FAIL: PC_SCRIPT=\"$bad\" ran"; status=1
        elif ! grep -q '^PC_SCRIPT: ' "$out/usb-bad/out.txt"; then
            echo "  FAIL: PC_SCRIPT=\"$bad\" failed without saying why:"; sed 's/^/    /' "$out/usb-bad/out.txt" | head -5; status=1
        fi
    done
    # tools/pcscript.py: a MAME input script as PC_SCRIPT words, which the
    # model runs, and back to the same script
    printf 'P1_UP joy=up\nP1_BUTTON1 joy=fire\nKEY5 key=5\nENTER keydown=28\n' >"$out/usb-bad/map.txt"
    printf '30 P1_UP ff\n30 P1_BUTTON1 ff\n36 KEY5 ff\n90 ENTER ff\n91 ENTER 00\n100 P1_UP 00\n' >"$out/usb-bad/mame.txt"
    if words=$(python3 -I "$kit/tools/pcscript.py" to-pc "$out/usb-bad/map.txt" "$out/usb-bad/mame.txt") &&
       python3 -I "$kit/tools/pcscript.py" to-mame "$out/usb-bad/map.txt" "$words" >"$out/usb-bad/back.txt" &&
       cmp -s "$out/usb-bad/mame.txt" "$out/usb-bad/back.txt" &&
       PC_OUT=$out/usb-bad PC_END=2000 PC_SCRIPT="0:computer=0 $words" "$out/usb-host/run" >/dev/null &&
       log_check "$out/usb-bad/log.txt" 'note "joy 11 key 5"' 'note "key 28 dn 0D m00"' >/dev/null; then
        echo "  tools/pcscript.py: a MAME script's inputs reach the plugin, and come back the same"
    else echo "  FAIL: tools/pcscript.py (words: ${words:-none}; $out/usb-bad)"; status=1; fi
fi
# MIDI on time (cvusb.h's MIDI_TIMED; test/midi-timed/main.c says what it
# plays): 16 steps 50 ms apart, made late by two busy stretches of 80 ms,
# still go out 50 ms apart with a lead of 100 ms, to a computer and then to
# a MIDI device on a hub
if wanted midi-timed; then
    PC_END=2000 run midi-timed-device "$kit/test/midi-timed" 'note "timed 16 late [0-2] dropped 0"' ' midi 90 3C 64$' ' midi 80 43 00$'
    PC_END=3500 PC_SCRIPT="0:computer=0 1600:midiin=90,40,40" run midi-timed-host "$kit/test/midi-timed" \
        'note "timed 16 late [0-2] dropped 0"' 'midi 90 3C 64 \(to the MIDI device\)' 'midi 80 43 00 \(to the MIDI device\)'
    for o in midi-timed-device midi-timed-host; do
        [ -f "$out/$o/log.txt" ] || continue
        awk '$2 == "midi" { if (n++ && ($1 - last < 48 || $1 - last > 52)) bad = 1; last = $1 } END { exit !(n == 16 && !bad) }' "$out/$o/log.txt" ||
            { echo "  FAIL: $o: the 16 messages aren't 50 ms apart ($out/$o/log.txt)"; status=1; }
    done
fi
# Wi-Fi through a Parrot Wi-Fi adapter (cvnet.h; test/net/main.c says what
# it does): the adapter's model (test/wifi) on a socket, the plugin joins its
# network and fetches a file from a server on 127.0.0.1, and then one that
# isn't there. No other network: the model only connects to 127.0.0.1
if wanted net; then
    model=$("$kit/test/wifi/build.sh" "$out/wifi-model/parrotwifi-model" 2>/dev/null) || model=
    if [ -z "$model" ]; then
        echo "net"; echo "  FAIL: test/wifi/build.sh didn't build the adapter's model"; status=1
    else
        www=$out/net-www; rm -rf "$www"; mkdir -p "$www/net"
        python3 -I -c 'import sys; open(sys.argv[1], "wb").write(bytes(i % 256 for i in range(3000)))' "$www/net/test.bin"
        rm -f "$out/net-port"
        python3 -I -c '
import functools, http.server, sys
h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=sys.argv[1])
h.func.log_message = lambda *a: None
s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), h)
open(sys.argv[2], "w").write(str(s.server_port))
s.serve_forever()' "$www" "$out/net-port" &
        www_pid=$!
        i=0; while [ ! -s "$out/net-port" ] && [ $i -lt 100 ]; do i=$((i + 1)); sleep 0.1; done
        here=$(pwd)
        cd "$out"                       # (a socket's path must be short: net.sock here)
        rm -f net.sock
        "$model" --socket net.sock --join-ms 30 --log net-model.log \
            --map "https://test.invalid/=http://127.0.0.1:$(cat net-port)/" >/dev/null 2>&1 &
        model_pid=$!
        i=0; while [ ! -S net.sock ] && [ $i -lt 100 ]; do i=$((i + 1)); sleep 0.05; done
        PC_NET=net.sock PC_END=6000 run net "$kit/test/net" 'note "net: 3000 bytes, sum 375876, 404"' \
            'net: the Wi-Fi adapter is plugged in'
        unset PC_NET
        kill $model_pid $www_pid 2>/dev/null || true
        wait $model_pid $www_pid 2>/dev/null || true
        cd "$here"
    fi
fi
# FujiNet through the adapter (cvnet.h's FUJI and TNFS; test/fujinet/main.c
# says what it does), on the adapter's model, with a TNFS server
# (test/wifi/tnfsserv.py) and an HTTP server on 127.0.0.1 and a FAT32 card:
# TNFS STAT and a game fetched to the card, the TNFS folder listed (with
# OPENDIRX, as the server's log shows), the Wi-Fi details, power save off
# and on (the model's log), unit N1 over HTTP, the lobby's app key for the
# player's name, and cvk_menu_start() with the game. Then the card: fsck,
# the game's bytes, the key's. And the game fetched to a full card
# (card_fill): CVNET_E_FULL, and nothing left behind
if wanted fujinet; then
    model=$("$kit/test/wifi/build.sh" "$out/wifi-model/parrotwifi-model" 2>/dev/null) || model=
    if [ -z "$model" ]; then
        echo "fujinet"; echo "  FAIL: test/wifi/build.sh didn't build the adapter's model"; status=1
    else
        www=$out/fn-www; rm -rf "$www"; mkdir -p "$www/net"
        python3 -I -c 'import sys; open(sys.argv[1], "wb").write(bytes(i % 256 for i in range(3000)))' "$www/net/test.bin"
        tnfs=$out/fn-tnfs; rm -rf "$tnfs"; mkdir -p "$tnfs/fujinet"
        python3 -I -c 'import sys; open(sys.argv[1], "wb").write(bytes((i * 7 + (i >> 9)) & 255 for i in range(20000)))' "$tnfs/fujinet/game.col"
        mkdir -p "$tnfs/fujinet/more"; printf 0123456789 > "$tnfs/fujinet/b.rom"
        printf x > "$tnfs/fujinet/.hidden"; printf x > "$tnfs/fujinet/more/c.rom"
        rm -f "$out/fn-http-port" "$out/fn-tnfs-port" "$out/fn-tnfs.log"
        python3 -I -c '
import functools, http.server, sys
h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=sys.argv[1])
h.func.log_message = lambda *a: None
s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), h)
open(sys.argv[2], "w").write(str(s.server_port))
s.serve_forever()' "$www" "$out/fn-http-port" &
        www_pid=$!
        python3 -I "$kit/test/wifi/tnfsserv.py" "$tnfs" "$out/fn-tnfs-port" --log "$out/fn-tnfs.log" &
        tnfs_pid=$!
        i=0; while { [ ! -s "$out/fn-http-port" ] || [ ! -s "$out/fn-tnfs-port" ]; } && [ $i -lt 100 ]; do i=$((i + 1)); sleep 0.1; done
        printf 'tnfs://127.0.0.1:%s/\nhttp://127.0.0.1:%s/\n' "$(cat "$out/fn-tnfs-port")" "$(cat "$out/fn-http-port")" > "$out/fn-servers.txt"
        card "MS-DOS FAT32:MBRSPUD:fujinet" "$out/fn-servers.txt=/FujiNet/test-servers.txt" >/dev/null || status=1
        here=$(pwd)
        cd "$out"                       # (a socket's path must be short: fn.sock here)
        rm -f fn.sock
        "$model" --socket fn.sock --join-ms 30 --log fn-model.log >/dev/null 2>&1 &
        model_pid=$!
        i=0; while [ ! -S fn.sock ] && [ $i -lt 100 ]; do i=$((i + 1)); sleep 0.05; done
        PC_NET=fn.sock PC_CARD=$out/card-fujinet.cdr PC_END=15000 run fujinet "$kit/test/fujinet" \
            'cvk_menu_start\("/FujiNet/ColecoVision/game.col"\): the console goes back to the menu' \
            'back to the menu, which starts "/FujiNet/ColecoVision/game.col" \(if it can.t, its bottom line "20000 2 3000 375876 PARROT 3 1"\)'
        unset PC_NET
        # a full card (card_fill): the game doesn't fit, CVNET_E_FULL (-11)
        card "MS-DOS FAT32:MBRSPUD:fnfull" "$out/fn-servers.txt=/FujiNet/test-servers.txt" /FujiNet/ColecoVision >/dev/null || status=1
        card_fill fnfull
        PC_NET=fn.sock PC_CARD=$out/card-fnfull.cdr PC_END=6000 run fujinet-full "$kit/test/fujinet" 'note "fn: get_file: -11"'
        unset PC_NET
        kill $model_pid $www_pid $tnfs_pid 2>/dev/null || true
        wait $model_pid $www_pid $tnfs_pid 2>/dev/null || true
        cd "$here"
        card_fsck fujinet "MS-DOS FAT32"
        card_fsck fnfull "MS-DOS FAT32"
        if card_get fnfull /FujiNet/ColecoVision/game.col "$out/fn-full.col" 2>/dev/null; then
            echo "  FAIL: the full card has a game.col"; status=1
        else echo "  the full card: no game.col left behind"; fi
        if card_get fujinet /FujiNet/ColecoVision/game.col "$out/fn-game.col" && cmp -s "$out/fn-game.col" "$tnfs/fujinet/game.col"; then
            echo "  the card has the game from TNFS, byte for byte"
        else echo "  FAIL: /FujiNet/ColecoVision/game.col on the card isn't the TNFS server's"; status=1; fi
        if card_get fujinet /FujiNet/Settings/00010100.key "$out/fn-name.key" && [ "$(cat "$out/fn-name.key")" = PARROT ]; then
            echo "  /FujiNet/Settings/00010100.key: PARROT"
        else echo "  FAIL: the name's app key on the card isn't PARROT"; status=1; fi
        if grep -q "^OPENDIRX '' /fujinet 0" "$out/fn-tnfs.log" && grep -q "^READDIRX 0" "$out/fn-tnfs.log" &&
           grep -q "^CLOSEDIR" "$out/fn-tnfs.log"; then
            echo "  the TNFS server's log: OPENDIRX, READDIRX, CLOSEDIR"
        else echo "  FAIL: the TNFS server's log (fn-tnfs.log) has no extended listing"; status=1; fi
        if grep -q "power save off" "$out/fn-model.log" && grep -q "power save on" "$out/fn-model.log"; then
            echo "  the model's log: power save off, then on"
        else echo "  FAIL: the model's log (fn-model.log) has no power save off and on"; status=1; fi
    fi
fi
# a UF2 onto a Pico 2 in its USB bootloader (cvpico.h; test/pico/main.c says
# what it does), on the models' drives: all of it with a USB stick on the hub
# that nothing may touch, the Pico pulled out halfway and plugged in again,
# and an RP2040's bootloader and a drive that isn't a Pico 2, left alone
if wanted pico; then
    PC_PICO=boot PC_STICK=1 PC_END=3000 run pico "$kit/test/pico" 'note "pico: DONE 601"' \
        'the bootloader has all 600 blocks of the image' 'the USB stick was read 0 times and written 0 times'
    if [ -f "$out/pico/pico.uf2" ] && [ "$(wc -c < "$out/pico/pico.uf2")" -eq $((601 * 512)) ]; then
        echo "  pico.uf2: the 601 blocks the bootloader was given"
    else echo "  FAIL: $out/pico/pico.uf2 isn't 601 blocks"; status=1; fi
    PC_PICO=boot PC_SCRIPT="300:pico=off 600:pico=boot" PC_END=4000 run pico-pulled "$kit/test/pico" \
        'note "pico: LOST DONE 601"' 'the Pico was pulled out'
    PC_PICO=wrong PC_STICK=1 PC_END=1500 run pico-wrong "$kit/test/pico" 'note "pico: NOT_RP2350"' \
        '!the bootloader has' 'written 0 times'
    PC_PICO=rp2040 PC_END=1500 run pico-rp2040 "$kit/test/pico" 'note "pico: RP2040"' '!the bootloader has'
fi
# the SDK's font and text editor (cvfont.c, cvedit.c), which the models
# link when a plugin calls them (test/font/main.c): every character, and an
# editor that a USB keyboard types "Hi", Enter, "there" into
if wanted font; then
    PC_END=1500 PC_SCRIPT="$(cat "$kit/test/font/test.script")" run font "$kit/test/font" 'note "font: Hi\|there"'
fi
# the pico-sdk's alarms and repeating timers on the models' clock
# (test/host/include/pico/time.h; test/timers/main.c says what its note holds)
if wanted timers; then
    PC_END=1000 run timers "$kit/test/timers" 'note "timers 4[89][0-9] 9[0-9] 1 0 50"'
    at=$(awk '$2 == "note" && $6 == 1 {print $1; exit}' "$out/timers/log.txt")
    if [ -n "$at" ] && [ "$at" -ge 500 ] && [ "$at" -le 520 ]; then echo "  the 500 ms alarm: seen at $at ms"
    else echo "  FAIL: the 500 ms alarm was first seen at ${at:-no time}"; status=1; fi
fi
# the screen kernel's exit function (cvk_on_exit; test/leave/main.c): half
# a second passes, and 5 seconds, past its CVK_EXIT_MS, fails, as the
# watchdog would cut it off. Then the console's side in MAME
# (test/leave/leave.lua): parked, it waits out 4 s of $00 for the menu,
# after RESET and after the controllers' way back
if wanted leave; then
    PC_END=1500 PC_SCRIPT="500:key=1 700:key=" run leave "$kit/test/leave" \
        "cvk_on_exit's function: 50[0-9] ms of its 3000" 'bottom line "left after 500 ms"'
    o=$out/leave-late
    rm -rf "$o"; mkdir -p "$o"
    echo leave-late
    if PC_OUT=$o PC_END=1500 PC_SCRIPT="500:key=2 700:key=" "$out/leave/run" >"$o/out.txt"; then
        echo "  FAIL: the model passed an exit function that runs 2 s past its time"; status=1
    elif grep -q "didn't return in its 3000 ms" "$o/out.txt" && grep -q 'with no note (the watchdog)' "$o/log.txt"; then
        echo "  the model fails it, as it should: the watchdog cuts it off at 3000 ms"
    else
        echo "  FAIL: the model failed it for something else:"; head -3 "$o/out.txt" | sed 's/^/    /'; status=1
    fi
    if [ $have_mame = 1 ]; then
        m=$out/leave-mame
        rm -rf "$m"; mkdir -p "$m"
        (cd "$m" && sjasmplus --nologo "$kit/sdk/firmware/revc/midihello/midihello.asm" >/dev/null 2>&1 &&
            sjasmplus --nologo "$kit/sdk/firmware/revc/midihello/handoff.asm" >/dev/null 2>&1)
        for how in reset combo; do
            LEAVE_KERNEL=$m/mhkernel.bin LEAVE_HANDOFF=$m/handoff.bin LEAVE_HOW=$how LEAVE_GAP=4 \
                SDL_VIDEODRIVER=dummy mame $mame_system ${MAME_ROMPATH:+-rompath "$MAME_ROMPATH"} -cart "$m/mhkernel.bin" \
                -video none -videodriver dummy -window -nomaximize -sound none \
                -nothrottle -skip_gameinfo -seconds_to_run 30 \
                -cfg_directory "$m/cfg" -nvram_directory "$m/nvram" \
                -autoboot_script "$kit/test/leave/leave.lua" 2>&1 | grep '^leave:' >"$m/$how.txt" || true
            if grep -q '| ok$' "$m/$how.txt"; then echo "  MAME, $how: the parked console waits out 4 s of \$00, then boots the menu"
            else echo "  FAIL in MAME ($how): $(cat "$m/$how.txt")"; status=1; fi
        done
    fi
fi
# a plugin built from sources outside its folder (test/vendor/src/main.c
# says how): --src for its own code, --vendor for someone else's, which is
# built without UBSan and warnings, --include and --define
if wanted vendor; then
    PC_END=500 run vendor "$kit/test/vendor/src" --src ../more/twice.c --vendor '../lib/*.c' \
        --include ../lib/include --include ../more --define VENDOR_ANSWER=42 'note "vendor 42 14"'
    if PC_OUT=$out/vendor PC_END=500 "$out/vendor/run" 2>&1 >/dev/null | grep -q 'runtime error'; then
        echo "  FAIL: UBSan reported lib/, which --vendor builds without it"; status=1
    else echo "  lib/ (--vendor): no warnings, and nothing from UBSan"; fi
    # PC_END past 71 minutes (2^32 us): it's still running when PC_WALL stops it
    # (its own folder: sim/test.sh compares its log with vendor's)
    mkdir -p "$out/vendor-long"
    if PC_OUT=$out/vendor-long PC_WALL=1 PC_END=4295000 "$out/vendor/run" >/dev/null 2>&1; then
        echo "  FAIL: PC_END=4295000 ended early"; status=1
    else echo "  PC_END: past 71 minutes"; fi
fi
# tools/wavlevel.py --check --emulator: an emulator's level is the game's
# own. Tones made here: a game at -26 dBFS (under the cartridges' range),
# and the plugin's recordings of it 3 dB quieter, 3 dB louder, and clipping
if wanted wavlevel; then
    echo wavlevel
    w=$out/wavlevel
    rm -rf "$w"; mkdir -p "$w"
    python3 -I - "$w" <<'PY'
import math, os, struct, sys, wave
def tone(name, db, clip=False):
    a = 32767 * 10 ** (db / 20) * math.sqrt(2)
    v = [int(max(-32768, min(32767, a * math.sin(2 * math.pi * 440 * i / 22050)))) for i in range(22050 * 4)]
    if clip:
        v[1000] = 32767
    with wave.open(os.path.join(sys.argv[1], name), "wb") as f:
        f.setnchannels(1); f.setsampwidth(2); f.setframerate(22050)
        f.writeframes(struct.pack(f"<{len(v)}h", *v))
tone("game.wav", -26); tone("quieter.wav", -29); tone("louder.wav", -23); tone("clips.wav", -26, True)
PY
    wl() { python3 -I "$kit/tools/wavlevel.py" "$@" >>"$w/out.txt" 2>&1; }
    if ! wl --check "$w/game.wav" && wl --check --emulator "$w/game.wav" &&
        wl --check --emulator --span "$w/game.wav" "$w/quieter.wav" && ! wl --check --emulator --span "$w/game.wav" "$w/louder.wav" &&
        ! wl --check --emulator "$w/clips.wav"; then
        echo "  --emulator: a game under the cartridges' range passes; 3 dB quieter than it passes, 3 dB louder or clipping fails"
    else echo "  FAIL: wavlevel.py --emulator:"; grep -E "OK|FAIL" "$w/out.txt" | sed 's/^/    /'; status=1; fi
fi
# tools/mame/bios.sh's bios_extract finds the ColecoVision BIOS by its CRC,
# whatever the file's name: a stand-in with the BIOS's size and CRC (8 KB of
# 00s and 4 bytes that make the CRC 3aa93ef3), as coleco.rom in a coleco.zip
if wanted bios-extract; then
    echo bios-extract
    b=$out/bios-extract
    rm -rf "$b"; mkdir -p "$b/one" "$b/two" "$b/wrong"
    python3 -I - "$b" <<'PY'
import os, sys, zipfile, zlib
b = sys.argv[1]
def crc_with(tail):
    return zlib.crc32(bytes(8188) + tail)
# the 4 bytes: the CRC is affine in their bits, so solve for them over GF(2)
c0 = crc_with(bytes(4))
cols = [crc_with((1 << i).to_bytes(4, "little")) ^ c0 for i in range(32)]
want = 0x3AA93EF3 ^ c0
# Gaussian elimination: each bit of x is a column; reduce the 32 columns to a basis
basis = {}                      # pivot bit -> (column value, the x bits that make it)
for i, v in enumerate(cols):
    x = 1 << i
    for p in sorted(basis, reverse=True):
        if v >> p & 1:
            v ^= basis[p][0]; x ^= basis[p][1]
    if v:
        basis[v.bit_length() - 1] = (v, x)
x, v = 0, want
for p in sorted(basis, reverse=True):
    if v >> p & 1:
        v ^= basis[p][0]; x ^= basis[p][1]
assert v == 0
data = bytes(8188) + x.to_bytes(4, "little")
assert zlib.crc32(data) == 0x3AA93EF3 and len(data) == 8192
open(os.path.join(b, "standin.rom"), "wb").write(data)
with zipfile.ZipFile(os.path.join(b, "two", "coleco.zip"), "w") as z:
    z.writestr("coleco.rom", data)
with zipfile.ZipFile(os.path.join(b, "wrong", "coleco.zip"), "w") as z:
    z.writestr("313_10031-4005_73108a.u2", data[:-1] + bytes([data[-1] ^ 1]))
PY
    if (MAME_ROMPATH="$b/one;$b/wrong;$b/two"; unset CV_BIOS; bios_extract "$b/got.rom") && cmp -s "$b/got.rom" "$b/standin.rom" &&
        ! (MAME_ROMPATH="$b/one;$b/wrong"; unset CV_BIOS; bios_extract "$b/no.rom" 2>/dev/null) &&
        (CV_BIOS=$b/two/coleco.zip bios_extract "$b/got2.rom") && cmp -s "$b/got2.rom" "$b/standin.rom"; then
        echo "  the BIOS by its CRC: coleco.rom in the third folder's coleco.zip, not the wrong CRC under MAME's name; CV_BIOS a zip"
    else echo "  FAIL: bios_extract"; status=1; fi
fi
# (tools/new-plugin.py finds the end of the tests by this line's start)
[ $status = 0 ] && if [ $have_mame = 1 ]; then echo "all checks passed (pictures: $out/*/screen.png)"
else echo "all checks passed on the models, with no MAME step (above: why) (pictures: $out/*/screen.png)"; fi
exit $status
