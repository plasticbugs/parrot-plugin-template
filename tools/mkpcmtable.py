#!/usr/bin/env python3
"""tools/mkpcmtable.py [ladder.json] > src/pcm_table.h

The DAC table the recording plays through: 256 even levels over 0.15 to 2.40
of the three tones' sum, on the ladder measured on a real console. It is the
movie player's (mkaudio.py --smooth --window 0.15,2.40): of the settings
within 0.6 of a step of each level, a path is picked so that neighbouring
levels change the tones as little as possible, for the sample's three writes
in the order tone 2, tone 1, tone 0.
"""
import json, os, sys
LO, HI, N, WEIGHT = 0.15, 2.40, 256, 0.5
path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "ladder.json")
A = json.load(open(path))["amp"]
T = [(a, b, c) for a in range(16) for b in range(16) for c in range(16)]
S = [A[0][a] + A[1][b] + A[2][c] for a, b, c in T]
step = (HI - LO) / (N - 1)
want = [LO + i * step for i in range(N)]
cand = [[k for k in range(4096) if abs(S[k] - w) <= 0.6 * step] or
        [min(range(4096), key=lambda k: abs(S[k] - w))] for w in want]
def off(i, k): return WEIGHT * ((S[k] - want[i]) / step) ** 2
def glitch(p, q):
    d0 = A[0][T[q][0]] - A[0][T[p][0]]
    d1 = A[1][T[q][1]] - A[1][T[p][1]]
    return ((d1 + d0) ** 2 + d0 ** 2) / step ** 2
cost, back = [off(0, k) for k in cand[0]], [None]
for i in range(1, N):
    c, b = [], []
    for k in cand[i]:
        t = [cost[j] + glitch(p, k) for j, p in enumerate(cand[i - 1])]
        j = min(range(len(t)), key=t.__getitem__)
        c.append(t[j] + off(i, k)); b.append(j)
    cost = c; back.append(b)
k = min(range(len(cost)), key=cost.__getitem__)
out = [0] * N
for i in range(N - 1, -1, -1):
    out[i] = cand[i][k]
    if i: k = back[i][k]
print("// pcm_table.h -- made by tools/mkpcmtable.py: 256 even DAC levels, each as\n"
      "// tone 0's attenuation << 8 | tone 1's << 4 | tone 2's. 128 is silence.\n"
      "#pragma once\n#include <stdint.h>\n#define PCM_REST 128\nstatic const uint16_t pcm_table[256] = {")
for i in range(0, N, 12):
    print("    " + " ".join("0x%X%X%X," % T[k] for k in out[i:i + 12]))
print("};")
