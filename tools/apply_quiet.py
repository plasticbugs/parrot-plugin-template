#!/usr/bin/env python3
"""apply_quiet.py SDK_DIR [--dry-run] | apply_quiet.py --check FILE...

The quiet layout for the frame kernel: each frame's list at $9000-$9FFF, in
the kernel's own 8K, instead of $C000. Core 1 serves $8000-$8FFF from the
kernel's bank and $9000-$9FFF from the list's, picked by A12 (cvfserve.S's
LOOKUP: one immediate, the same cycles). The console's A13-A15 then stay as
they are through a frame and its /8000 select stays the one that falls, but
for the frame start's selects at $FF80+, which keep their place. With lists
at $C000 every list read switched the console's decoder from /8000 to /C000,
and without the Super Game Module that gave full-screen glitches (Castle and
Galaga, 2026-11-29); the quiet layout played clean.

SDK_DIR is a copy of the cart's SDK: a plugin's sdk/, the kit's sdk/, or the
cart repository's root. Patched there:
  gbcv/kernel/gbkernel.asm              LIST EQU 0x9000, and an ASSERT
  firmware/revc/sdk/cvfserve.S          LOOKUP's bank bit A12 (sbfx #11)
  firmware/revc/sdk/cvframes.c          the C loops' bank bit, publish at $1000
  firmware/revc/sdk/cvframes.h          CVF_LIST_AT 0x9000, CVF_LIST_MAX 4K
  firmware/revc/sdk/test/cvframes_sim.py  the list where the kernel reads it
  gbcv/kernel/mamecart.lua              (the cart repository's) the list where
                                        the kernel reads it
and, when SDK_DIR's parent has them, the MAME scripts that play the cart:
  tools/mame/replay.lua, tools/mame/controllers.lua, tools/mame/heal.lua,
  test/heal.lua                         the list where the kernel reads it

It is idempotent: a file already quiet is left alone. Each file must be one
of the known before-states; if any isn't (a plugin that changed its sdk/),
nothing is written and it says which file and which part it didn't find.
Other Lua scripts under the plugin that tap $C000, and C code that reads the
bus pins and picks out A14 (Vectrex's start watch), are listed to look at. A
frame plugin with a Z80 kernel of its own (outside sdk/) that still reads a
list at $C000 is refused: the quiet loop serves $C000 from the kernel's bank.

--check FILE...: does a built .elf or .CVP have the quiet kernel and LOOKUP?
Prints one line each; exits 0 if all are quiet, 1 if any is old or mixed,
2 if one has no frame kernel at all (a screen-kernel plugin).

Python 3.8 or newer, standard library only."""
import argparse
import os
import re
import sys

# ---- the edits ------------------------------------------------------------------------
# Each edit: (what, [(old, new), ...], required). The first alternative whose
# old text is in the file exactly once is used. A required edit with none
# found refuses the file. 'all' as required: every occurrence, at least one.

KERNEL_NOTE = (
    ";\n"
    "; The list is in the kernel's own 8K ($8000-$9FFF): the cart serves $9000-\n"
    "; $9FFF from the list's bank (A12 picks it), so through a frame A13-A15\n"
    "; stay as they are and the console's /8000 select stays the one active,\n"
    "; but for the frame start's selects at $FF80+. A list is 4K at most (a\n"
    "; frame's time holds about 2,600 bytes).\n")

KERNEL = [
    ("the header's list address",
     [("; reports the controller to the cart, takes that frame's command list at\n; $C000, and runs it.\n",
       "; reports the controller to the cart, takes that frame's command list at\n; $9000, and runs it.\n"
       + KERNEL_NOTE)], True),
    ("the seq select's comment",
     [(";                       by putting the next list at $C000 (an empty one if",
       ";                       by putting the next list at $9000 (an empty one if")], False),
    ("the list format's heading", [("; A list, at $C000:", "; A list, at $9000:")], False),
    ("LIST", [("LIST            EQU     0xC000",
               "LIST            EQU     0x9000          ; (cvframes.h: CVF_LIST_AT)")], True),
    ("the frame start's comment",
     [("; the cart puts this frame's list at $C000", "; the cart puts this frame's list at $9000")], False),
    ("the kernel's end",
     [('                SAVEBIN "gbkernel.bin",0x8000,0x4000',
       '                ASSERT  $ <= LIST                ; (the kernel below its list)\n'
       '                SAVEBIN "gbkernel.bin",0x8000,0x4000')], True),
]

SERVE = [
    ("the A12 check",
     [('#if GPIO_A14 != 8\n#error "cvfserve.S: A14 on GPIO 8 (the bank; perm.h\'s MEGA_INDEX)"\n#endif\n',
       '#if GPIO_A14 != 8\n#error "cvfserve.S: A14 on GPIO 8 (perm.h\'s MEGA_INDEX)"\n#endif\n'
       '#if GPIO_A12 != 11\n#error "cvfserve.S: A12 on GPIO 11 (the bank: the list at $9000-$9FFF)"\n#endif\n')],
     True),
    ("LOOKUP's comment",
     [("// (r7 is the list's bank less the kernel's: A14, GPIO 8, picks.)",
       "// (r7 is the list's bank less the kernel's: A12, GPIO 11, picks: the list\n"
       "// at $9000-$9FFF, in the kernel's 8K, gbkernel.asm's LIST. The selects at\n"
       "// $FF80+ have A12 too: their bytes are the list bank's, as they were.)")], False),
    ("LOOKUP's bank bit",
     [("        sbfx    r2, r0, #8, #1              // A14: all ones, or 0",
       "        sbfx    r2, r0, #11, #1             // A12: all ones, or 0")], True),
]

FRAMES_C = [
    ("the list's place",
     [("#define BANK 0x4000\n",
       "#define BANK 0x4000\n"
       "// the list is at CVF_LIST_AT ($9000-$9FFF), in the kernel's 8K: A12 picks its bank\n"
       "#define LIST_BIT BIT(12)\n#define LIST_OFF ((uint32_t)CVF_LIST_AT - 0x8000u)\n"
       "_Static_assert(CVF_LIST_AT == 0x9000 && CVF_LIST_MAX == 0x1000, \"cvfserve.S's bank bit is A12\");\n")],
     True),
    ("the C loops' bank bit", [("in & A14_BIT ? cur : fixed", "in & LIST_BIT ? cur : fixed")], "all"),
    ("cvf_publish's limit",
     [("    if (f_ready || n > BANK) return false;", "    if (f_ready || n > CVF_LIST_MAX) return false;")], True),
    ("cvf_publish's copy",
     [("    for (size_t i = 0; i < n; i++) buf[bindex((uint32_t)i)] = perm_lut[list[i]];",
       "    for (size_t i = 0; i < n; i++) buf[bindex(LIST_OFF + (uint32_t)i)] = perm_lut[list[i]];")], True),
]

FRAMES_H = [
    ("core 1's map",
     [("//           $C000-$FFFF the list for this frame. Each frame the kernel reads",
       "//           $9000-$9FFF (A12 high) the list for this frame, in the kernel's\n"
       "//           own 8K, so the address's top lines and the console's /8000\n"
       "//           select stay as they are through a frame. Each frame the kernel reads")], True),
    ("the seq select", [("published the one at $C000.", "published the one at $9000.")], True),
    ("CVF_LIST_MAX",
     [("// been taken yet. n <= CVF_LIST_MAX.\n#define CVF_LIST_MAX 0x4000",
       "// been taken yet. n <= CVF_LIST_MAX: the list's 4K at $9000 (a frame's time\n"
       "// holds about 2,600 bytes of one).\n#define CVF_LIST_AT  0x9000\n#define CVF_LIST_MAX 0x1000")], True),
]

SIM = [
    ("the Kernel's list address",
     [("        self.frame = -1                    # the list at $C000\n",
       "        self.frame = -1                    # the list at LIST_AT\n"
       "        # where the kernel takes its list (LD HL,LIST after the seq select): $9000, the\n"
       "        # kernel's 8K (A12 picks the list's bank), or $C000 in older kernels (A14)\n"
       "        j = bytes(image[:0x400]).find(bytes([0xf6, 0xf0, 0x6f, 0x7e, 0x21]))\n"
       "        self.list_at = image[j + 5] | image[j + 6] << 8 if j >= 0 else 0xc000\n"
       "        self.list_end = 0xff80 if self.list_at == 0xc000 else self.list_at + 0x1000\n")], True),
    ("peek",
     [("    def peek(self, a):\n        if a >= 0xc000:\n            if a >= 0xff80: return 0\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - 0xc000] if a - 0xc000 < len(l) else 0\n",
       "    def in_list(self, a): return self.list_at <= a < self.list_end\n\n"
       "    def peek(self, a):\n        if a >= 0xff80: return 0\n        if self.in_list(a):\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - self.list_at] if a - self.list_at < len(l) else 0\n"),
      ("    def peek(self, a):\n        if a >= 0xc000:\n            if a >= 0xffc0: return 0\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - 0xc000] if a - 0xc000 < len(l) else 0\n",
       "    def in_list(self, a): return self.list_at <= a < self.list_end or (self.list_at == 0xc000 and a >= 0xc000)\n\n"
       "    def peek(self, a):\n        if a >= 0xffc0: return 0\n        if self.in_list(a):\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - self.list_at] if a - self.list_at < len(l) else 0\n")], True),
    ("the expected bytes",
     [("(a >= 0xc000 and self.frame >= len(self.lists))", "(self.in_list(a) and self.frame >= len(self.lists))")],
     True),
    ("the published list",
     [("                for i, b in enumerate(lists[f]): lmem[which * BANK + mega_index(i)] = b",
       "                lo = (k.list_at - 0x8000) & 0x3fff        # the list's place in its bank ($1000 at $9000, 0 at $C000)\n"
       "                for i, b in enumerate(lists[f]): lmem[which * BANK + mega_index(lo + i)] = b")], True),
]

LUA_DETECT = '''-- where the frame kernel takes its list: LD HL,LIST after the frame start's
-- seq select (OR $F0, LD L,A, LD A,(HL)); $9000 now, $C000 in older kernels
local function frames_list_at()
  for a = 0x8000, 0x8400 do
    if prog:read_u8(a) == 0xF6 and prog:read_u8(a + 1) == 0xF0 and prog:read_u8(a + 2) == 0x6F
       and prog:read_u8(a + 3) == 0x7E and prog:read_u8(a + 4) == 0x21 then
      return prog:read_u8(a + 5) | prog:read_u8(a + 6) << 8
    end
  end
  return 0xC000
end
-- the cart's reads: the selects ($FF80+) and the list (4K at $9000, or $C000-$FF7F)
local function install_cart(name, fn)
  local at = frames_list_at()
  if at == 0xC000 then return { prog:install_read_tap(0xC000, 0xFFFF, name, fn) }, at end
  return { prog:install_read_tap(0xFF80, 0xFFFF, name, fn), prog:install_read_tap(at, at + 0x0FFF, name .. "_list", fn) }, at
end
'''
PROG1 = 'local prog = manager.machine.devices[":maincpu"].spaces["program"]\n'
PROG2 = 'local prog, iosp = cpu.spaces["program"], cpu.spaces["io"]\n'

REPLAY = [
    ("the finder", [(PROG1, PROG1 + LUA_DETECT)], True),
    ("the cart's tap",
     [('  replay_tap = prog:install_read_tap(0xC000, 0xFFFF, "cart", function(offset, d, mask)\n',
       '  local LIST_AT\n  local function cart(offset, d, mask)\n')], True),
    ("the list's bytes",
     [('    return bytes:byte(offset - 0xC000 + 1) or 0\n  end)\nelse\n',
       '    return bytes:byte(offset - LIST_AT + 1) or 0\n  end\n  replay_tap, LIST_AT = install_cart("cart", cart)\nelse\n')],
     True),
    ("the header", [("--   the frame kernel ('F' records)   a list at $C000, a new one for each",
                     "--   the frame kernel ('F' records)   a list at $9000 ($C000 in older kernels), a new one for each")],
     False),
]
CONTROLLERS = [
    ("the finder", [(PROG1, PROG1 + LUA_DETECT)], True),
    ("the cart's tap",
     [('controllers_tap = prog:install_read_tap(0xC000, 0xFFFF, "cart", function(offset, d, mask)\n',
       'local LIST_AT\nlocal function cart(offset, d, mask)\n')], True),
    ("the list's bytes",
     [('  return EMPTY:byte(offset - 0xC000 + 1) or 0\nend)\n',
       '  return EMPTY:byte(offset - LIST_AT + 1) or 0\nend\ncontrollers_tap, LIST_AT = install_cart("cart", cart)\n')],
     True),
]
HEAL = [
    ("the finder", [(PROG2, PROG2 + LUA_DETECT)], True),
    ("the cart's tap",
     [('heal_cart = prog:install_read_tap(0xC000, 0xFFFF, "heal_cart", function(offset, d, mask)\n',
       'local LIST_AT\nlocal function heal_read(offset, d, mask)\n')], True),
    ("the list's bytes",
     [('  return bytes:byte(offset - 0xC000 + 1) or 0\nend)\n',
       '  return bytes:byte(offset - LIST_AT + 1) or 0\nend\nheal_cart, LIST_AT = install_cart("heal_cart", heal_read)\n')],
     True),
    ("the header", [("list at $C000 for each read of $FFF0 | seq)",
                     "list at $9000, $C000 in older kernels, for each read of $FFF0 | seq)")], False),
]

MAMECART = [
    ("the finder", [(PROG1, PROG1 + LUA_DETECT)], True),
    ("the cart's tap",
     [('tap = prog:install_read_tap(0xC000, 0xFFFF, "gbcart", function(offset, d, mask)\n',
       'local LIST_AT\nlocal function gbcart(offset, d, mask)\n')], True),
    ("the list's index", [("  local i = offset - 0xC000 + 1\n", "  local i = offset - LIST_AT + 1\n")], True),
    ("the list's bytes",
     [("  return cur:byte(i) or 0\nend)\n",
       '  return cur:byte(i) or 0\nend\ntap, LIST_AT = install_cart("gbcart", gbcart)\n')], True),
    ("the header",
     [("-- cart image at $8000; this script answers reads of $C000-$FFFF the way the\n"
       "-- cart's core 1 would: the four report reads at the start of each frame,\n"
       "-- and the list at $C000, a new one for each $FFF0+seq read, each run once.\n",
       "-- cart image at $8000; this script answers the reads the cart's core 1\n"
       "-- would: the four report reads at the start of each frame, and the list\n"
       "-- where the kernel reads it ($9000, or $C000 in older kernels), a new one\n"
       "-- for each $FFF0+seq read, each run once.\n")], False),
]

# (path, edits, done marker, texts that mustn't be left, required file)
SDK_FILES = [
    ("gbcv/kernel/gbkernel.asm", KERNEL, "LIST            EQU     0x9000", [r"(?i)c000"], True),
    ("firmware/revc/sdk/cvfserve.S", SERVE, "sbfx    r2, r0, #11, #1", [r"sbfx\s+r2, r0, #8, #1", r"\$C000"], True),
    ("firmware/revc/sdk/cvframes.c", FRAMES_C, "#define LIST_BIT BIT(12)",
     [r"A14_BIT \? cur", r"bindex\(\(uint32_t\)i\)\]", r"\$C000"], True),
    ("firmware/revc/sdk/cvframes.h", FRAMES_H, "#define CVF_LIST_AT  0x9000", [r"\$C000", r"CVF_LIST_MAX 0x4000"], True),
    ("firmware/revc/sdk/test/cvframes_sim.py", SIM, "self.list_at",
     [r"if a >= 0xc000:", r"mega_index\(i\)\]"], False),
    ("gbcv/kernel/mamecart.lua", MAMECART, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"],
     False),
]
LUA_FILES = [
    ("tools/mame/replay.lua", REPLAY, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
    ("tools/mame/controllers.lua", CONTROLLERS, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
    ("tools/mame/heal.lua", HEAL, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
    ("test/heal.lua", HEAL, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
]


class Refused(Exception):
    pass


def patch_text(rel, s, edits, marker, leftovers):
    """(new text, 'patched'|'quiet'); raises Refused"""
    if marker in s:
        bad = [p for p in leftovers if re.search(p, s)]
        if bad:
            raise Refused(f"{rel}: half quiet (it has {marker.strip()!r} but still {bad[0]!r}); fix it by hand")
        return s, "quiet"
    for what, alts, required in edits:
        if required == "all":
            hits = [(o, n) for o, n in alts if o in s]
            if not hits:
                raise Refused(f"{rel}: {what} not found ({alts[0][0].strip()[:60]!r})")
            for o, n in hits:
                s = s.replace(o, n)
            continue
        for o, n in alts:
            c = s.count(o)
            if c == 1:
                s = s.replace(o, n)
                break
            if c > 1:
                raise Refused(f"{rel}: {what} is there {c} times, expected once ({o.strip()[:60]!r})")
        else:
            if required:
                raise Refused(f"{rel}: {what} not found ({alts[0][0].strip()[:60]!r}): not a copy this script knows")
    left = [p for p in leftovers if re.search(p, s)]
    if left:
        line = next(l for l in s.splitlines() if re.search(left[0], l))
        raise Refused(f"{rel}: still assumes $C000 after the patch ({line.strip()[:70]!r}): not a copy this "
                      "script knows")
    return s, "patched"


def own_kernels(root, sdk):
    """a frame plugin's own Z80 kernels (outside sdk/) that still take a list at $C000"""
    cm = os.path.join(root, "CMakeLists.txt")
    try:
        text = re.sub(r"#[^\n]*", "", open(cm, encoding="utf-8", errors="replace").read())
    except OSError:
        return []
    if not re.search(r"\b(cvframes_use|parrotcart_frames)\s*\(", text):
        return []
    found = []
    for d, dirs, files in os.walk(root):
        dirs[:] = [x for x in dirs if not x.startswith((".", "build")) and os.path.join(d, x) != sdk]
        for n in files:
            if n.lower().endswith((".asm", ".z80", ".s80")):
                p = os.path.join(d, n)
                t = open(p, encoding="utf-8", errors="replace").read()
                code = "\n".join(l.split(";")[0] for l in t.splitlines())
                # a ColecoVision cart image (ORG $8000) that names $C000: not the code of a
                # system the plugin emulates (the MSX plugin's C-BIOS)
                if re.search(r"(?im)^\s*ORG\s+(0x8000|\$8000|8000h)\b", code) and \
                        re.search(r"(?i)\b0xC000\b|\$C000\b|\bC000h\b", code):
                    found.append(os.path.relpath(p, root))
    return found


# wording only, applied wherever the old text is still there (also to a
# copy that is otherwise quiet already)
WORDING = {
    "firmware/revc/sdk/test/cvframes_sim.py": [
        ("its opcode fetches and operands from the fixed bank, its list's bytes from\n"
         "$C000 on, the four selects of a frame's start, the NMI through the BIOS's\n",
         "its opcode fetches and operands from the fixed bank, its list's bytes from\n"
         "$9000 on ($C000 in older kernels), the four selects of a frame's start, the\n"
         "NMI through the BIOS's\n")],
}


def apply(sdk, dry):
    sdk = os.path.abspath(sdk)
    if not os.path.isdir(os.path.join(sdk, "firmware", "revc", "sdk")):
        raise Refused(f"{sdk}: no firmware/revc/sdk here: give a plugin's sdk/ (or the cart repository's root)")
    # a plugin's (or the kit's) sdk/: its parent has the MAME scripts; the cart repository's root has none
    root = os.path.dirname(sdk) if os.path.basename(sdk) == "sdk" else None
    todo, report = [], []
    for rel, edits, marker, leftovers, needed in SDK_FILES:
        p = os.path.join(sdk, rel)
        if not os.path.exists(p):
            if needed:
                raise Refused(f"{rel}: missing (an SDK copy from before the two-sample loop?): update sdk/ first")
            report.append(f"  skip     {rel} (not in this copy)")
            continue
        s = open(p, encoding="utf-8").read()
        new, state = patch_text(rel, s, edits, marker, leftovers)
        for old, better in WORDING.get(rel, []):
            if old in new:
                new = new.replace(old, better)
                state = "patched"
        todo.append((p, s, new))
        report.append(f"  {state:8} {rel}")
    if root:
        own = own_kernels(root, sdk)
        if own:
            raise Refused(f"{', '.join(own)}: the plugin's own kernel, served by cvframes' bus loop, reads its list "
                          "at $C000. The quiet loop serves $C000-$CFFF from the kernel's bank, so it would read its "
                          "own code there. Move its list to $9000-$9FFF (4K at most) first, then run this again")
    known = set()
    if root:
        for rel, edits, marker, leftovers in LUA_FILES:
            p = os.path.join(root, rel)
            known.add(os.path.normpath(p))
            if not os.path.exists(p):
                continue
            s = open(p, encoding="utf-8").read()
            if marker not in s and not re.search(r'install_read_tap\(0xC000, 0xFFFF, "', s):
                report.append(f"  skip     {rel} (it doesn't serve the frame kernel's list)")
                continue
            new, state = patch_text(rel, s, edits, marker, leftovers)
            todo.append((p, s, new))
            report.append(f"  {state:8} {rel}")
    notes = []
    if root:
        for d, dirs, files in os.walk(root):
            dirs[:] = [x for x in dirs if not x.startswith((".", "build")) and os.path.join(d, x) != sdk]
            for n in files:
                p = os.path.normpath(os.path.join(d, n))
                if n.endswith(".lua") and p not in known:
                    try:
                        t = open(p, encoding="utf-8", errors="replace").read()
                    except OSError:
                        continue
                    if re.search(r'install_read_tap\(\s*0x[cC]000\s*,\s*0x[fF]{4}\s*,\s*"', t):
                        notes.append(f"  look at  {os.path.relpath(p, root)}: it taps $C000 (a list served there?)")
                elif n.endswith((".c", ".h", ".S", ".cpp")) and "vendor" not in os.path.relpath(p, root).split(os.sep):
                    # plugin code that reads the bus pins itself and picks out A14:
                    # it takes $C000-$FFFF for the list (Vectrex's start watch)
                    try:
                        t = open(p, encoding="utf-8", errors="replace").read()
                    except OSError:
                        continue
                    if re.search(r"\bgpio_in\b", t) and re.search(r"\bGPIO_A14\b|\bA14_BIT\b|\bBIT\(\s*14\s*\)", t):
                        notes.append(f"  look at  {os.path.relpath(p, root)}: it reads the bus pins and picks out A14 "
                                     "(list reads at $C000-$FFFF?). The list is at $9000 now: A12 high, A13 and A14 low")
    if not dry:
        for p, old, new in todo:
            if new != old:
                with open(p, "w", encoding="utf-8") as f:
                    f.write(new)
    return report, notes


# ---- --check ---------------------------------------------------------------------------
LOOKUP_TAIL = bytes.fromhex("3a40624443 08")          # ands r2, r7; add r2, r12; lsrs r3, r0, #1
LOOKUP_QUIET = bytes.fromhex("40f3c022") + LOOKUP_TAIL  # sbfx r2, r0, #11, #1 (A12)
LOOKUP_OLD = bytes.fromhex("40f30022") + LOOKUP_TAIL    # sbfx r2, r0, #8, #1 (A14)
KERNEL_SEQ = bytes.fromhex("f6f06f7e21")                # or $F0; ld l,a; ld a,(hl); ld hl,LIST


def check(path):
    """(status, line): status 0 quiet, 1 old or mixed, 2 no frame kernel"""
    b = open(path, "rb").read()
    lists, i = [], b.find(KERNEL_SEQ)
    while i >= 0:
        if i + 7 <= len(b):
            lists.append(b[i + 5] | b[i + 6] << 8)
        i = b.find(KERNEL_SEQ, i + 1)
    q, o = b.count(LOOKUP_QUIET), b.count(LOOKUP_OLD)
    if not lists and (q or o):
        return 1, (f"{path}: NOT checked: cvframes' bus loop (LOOKUP on {'A12' if q else 'A14'}) with a kernel of its "
                   "own, not the SDK's gbkernel: see where that kernel reads its list (Dragon's Lair's dlkernel "
                   "reads $C000)")
    if not lists:
        return 2, f"{path}: no frame kernel (a screen-kernel plugin, or not a plugin)"
    at = ", ".join(sorted({f"${a:04X}" for a in lists}))
    loop = (f"LOOKUP on A12 x{q}" if q else "") + (" and " if q and o else "") + (f"LOOKUP on A14 x{o}" if o else "")
    if not loop:
        loop = "no cvf_serve2 LOOKUP (built without cvframes_serve2(): the C loop, not checked)"
    quiet = set(lists) == {0x9000} and q > 0 and o == 0
    return (0 if quiet else 1), f"{path}: {'quiet' if quiet else 'NOT quiet'}: list at {at}; {loop}"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("sdk", nargs="?", help="the SDK copy to patch (a plugin's sdk/)")
    ap.add_argument("--dry-run", action="store_true", help="say what it would do, write nothing")
    ap.add_argument("--check", nargs="+", metavar="FILE", help="built .elf or .CVP files to check")
    a = ap.parse_args()
    if a.check:
        worst = 0
        for p in a.check:
            st, line = check(p)
            print(line)
            worst = max(worst, st)
        sys.exit(worst)
    if not a.sdk:
        ap.error("give an SDK directory, or --check FILE")
    try:
        report, notes = apply(a.sdk, a.dry_run)
    except Refused as e:
        print(f"apply_quiet: REFUSED, nothing written: {e}")
        sys.exit(1)
    print(f"apply_quiet: {os.path.abspath(a.sdk)}{' (dry run)' if a.dry_run else ''}")
    for line in report + notes:
        print(line)
    print("apply_quiet: done" + (", with files to look at" if notes else ""))


if __name__ == "__main__":
    main()
