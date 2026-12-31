#!/bin/sh
# test/newplugin/test.sh -- tools/new-plugin.py's CMake line: a home folder
# with a space in its name is one word to CMake, and a plain one is
# written as it always was. No pico-sdk needed.
set -e
kit=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
line() {                                    # the HOME that CMake sees
    python3 "$kit/tools/new-plugin.py" --name "Home Test" --by Test --home "$1" --out "$tmp/$2" --features pads >/dev/null
    grep -q "$3" "$tmp/$2/CMakeLists.txt" || { echo "FAIL: --home \"$1\" isn't $3"; grep HOME "$tmp/$2/CMakeLists.txt"; exit 1; }
}
line "/My Games" spaced 'HOME "/My Games"'
line /GAMES plain 'HOME /GAMES'
echo "new-plugin.py's home folder: all right"
