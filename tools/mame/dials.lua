-- dials.lua: MAME's ColecoVision with two Super Action Controllers runs the
-- frame kernel built with DIALS, and this script is the cart behind it. It
-- turns each roller each way, at two speeds, and holds what the cart is told
-- against the interrupts the Z80 took. All the while each frame's list fills
-- the time a plugin's may (its blank part and the rest, less CVF_DIALS_T),
-- and the video RAM must hold what the lists wrote.
--
-- tools/mame-controllers.sh OUT dials runs it; MAME never opens a window.
if dials_loaded then return end
dials_loaded = true

local cpu = manager.machine.devices[":maincpu"]
local prog, io = cpu.spaces["program"], cpu.spaces["io"]
local ports = manager.machine.ioport.ports
for n, v in pairs({ ["Port 1 Controller"] = 0x02, ["Port 2 Controller"] = 0x20 }) do ports[":CTRLSEL"].fields[n].user_value = v end
local slide = { ports[":SAC_SLIDE1"].fields["Dial"], ports[":SAC_SLIDE2"].fields["Dial 2"] }
local yellow = { ports[":SAC_JOY1"].fields["Yellow Action Button P1"], ports[":SAC_JOY2"].fields["Yellow Action Button P2"] }
local orange = { ports[":SAC_KEYPAD1"].fields["Orange Action Button P1"], ports[":SAC_KEYPAD2"].fields["Orange Action Button P2"] }
local EI = prog:read_u8(0x8002) | prog:read_u8(0x8003) << 8

-- a list as full as a plugin's: 255-byte runs of a pattern that changes each frame
local RESERVE = 1700
local want, at, seed = {}, 0, 0
local function make()
  local b, t = {}, 660 + 130 + RESERVE            -- (the kernel's start, and the dials' time)
  local function run(limit, cost, last)
    while true do
      local n = math.min(255, (limit - t - last - 106) // cost, 0x1800 - at)
      if n < 8 then
        if at + 8 > 0x1800 then at = 0 else return end
      else
        b[#b + 1] = string.char(1, at & 0xFF, 0x40 | at >> 8, n)
        for k = 0, n - 1 do
          local v = (at + k) * 7 + seed & 0xFF
          b[#b + 1] = string.char(v)
          want[at + k] = v
        end
        at, t = (at + n) % 0x1800, t + 106 + cost * n
      end
    end
  end
  seed = seed + 37
  run(15960 - 600, 23, 54)
  b[#b + 1] = "\0"
  t = t + 54
  run(59736 - 1200, 31, 52)
  b[#b + 1] = "\0"
  return table.concat(b)
end

-- steps: {dial 1's speed, dial 2's, what's held}; speeds as MAME's port has them
local steps = {}
for _, v in ipairs({ { 0, 0 }, { 20, 0 }, { -20, 0 }, { 0, 20 }, { 0, -20 }, { 127, 0 }, { -127, 0 }, { 0, 127 }, { 0, -127 }, { 0, 0 } }) do
  steps[#steps + 1] = { v = v }
end
steps[#steps + 1] = { v = { 40, 0 }, off = true }   -- (interrupts not turned on)
for c = 1, 2 do
  steps[#steps + 1] = { v = { 0, 0 }, yellow = c }
  steps[#steps + 1] = { v = { 0, 0 }, orange = c }
end
local HOLD = 40
local frame, step, bad = 0, 0, 0
local seen, was, got = {}, { 0, 0 }, { 0, 0 }
local ints, ints_was, most, in_frame = 0, 0, 0, 0
local list, on = "\0\0", false
local nmi_at, nmi_ints, start_max, start_quiet, late = nil, 0, 0, 0, 0
local function now() return manager.machine.time:as_double() * 3579545 end
local function say(ok, s) print("dials: " .. s .. (ok and "" or "   <-- WRONG")); if not ok then bad = bad + 1 end end

local vram
for _, d in pairs(manager.machine.devices) do if d.spaces and d.spaces["vram"] then vram = d.spaces["vram"] end end
local checked, wrong = 0, 0
local function vram_check()                 -- at a frame's start: the last list has run
  for a, w in pairs(want) do
    checked = checked + 1
    if vram:read_u8(a) ~= w then wrong = wrong + 1 end
  end
end

local START_T = 820                         -- (arclist.h's ARC_START_T with CVF_DIALS, 789, and the wait for the NMI to be seen)
local function finish()
  say(wrong == 0, string.format("video RAM: %d bytes looked at, %d not the lists'", checked, wrong))
  say(start_quiet <= START_T, string.format("a list starts %d T after the NMI at most, %d with a dial turning", start_quiet, start_max))
  say(late == 0, string.format("%d frames missed", late))
  say(most <= 7, string.format("%d interrupts in a frame at most", most))
  print("dials: " .. (bad == 0 and "ok" or "FAILED"))
  manager.machine:exit()
end

local function check(s)
  local r = ints - ints_was
  local wants = { 0, 0 }
  if not s.off then for c = 1, 2 do wants[c] = s.v[c] == 0 and 0 or s.v[c] > 0 and 1 or -1 end end
  local ok = true
  for c = 1, 2 do ok = ok and (wants[c] == 0 and got[c] == 0 or wants[c] ~= 0 and got[c] * wants[c] > 0) end
  local total = math.abs(got[1]) + math.abs(got[2])
  ok = ok and math.abs(total - r) <= 1 and (wants[1] == 0 and wants[2] == 0) == (r == 0)
  local f = seen[0xD]
  local wf = 15 & ~(s.yellow and 1 << (s.yellow - 1) * 2 or 0) & ~(s.orange and 2 << (s.orange - 1) * 2 or 0)
  ok = ok and f == wf and seen[0xC] == 15 and seen[0x8] == 15
  say(ok, string.format("port %4d %4d%s: counted %4d %4d, %d interrupts, fires %X", s.v[1], s.v[2], s.off and " (off)" or "", got[1], got[2], r, f))
end

taps = {
  prog:install_read_tap(0x0038, 0x0038, "int", function() ints = ints + 1; in_frame = in_frame + 1 end),
  prog:install_read_tap(0x0066, 0x0066, "nmi", function()
    if nmi_at then late = late + 1 end
    nmi_at, nmi_ints = now(), ints
  end),
  prog:install_read_tap(EI, EI, "ei", function() return on and 0xFB or 0x00 end),
  prog:install_read_tap(0x9000, 0x9FFF, "list", function(o)
    if o == 0x9000 and nmi_at then
      local t = now() - nmi_at
      start_max = math.max(start_max, t)
      if ints == nmi_ints then start_quiet = math.max(start_quiet, t) end
      nmi_at = nil
    end
    return list:byte(o - 0x9000 + 1) or 0
  end),
  prog:install_read_tap(0xFF80, 0xFFFF, "sel", function(o)
    local slot, n = o >> 4 & 15, o & 15
    seen[slot] = n
    local d = slot == 0xB and 1 or slot == 0x9 and 2
    if d then
      local m = n - was[d] & 15
      got[d] = got[d] + (m < 8 and m or m - 16)
      was[d] = n
    elseif slot == 15 then
      most = math.max(most, in_frame)
      in_frame = 0
      frame = frame + 1
      if frame > 2 then vram_check() end
      list = make()
      if frame % HOLD == HOLD - 6 and steps[step] then               -- let it come to rest, still counting
        for c = 1, 2 do slide[c]:set_value(0) end
      elseif frame % HOLD == 0 then
        if steps[step] then check(steps[step]) end
        step = step + 1
        local s = steps[step]
        if not s then finish() return 0xFF end
        got, ints_was, on = { 0, 0 }, ints, not s.off
        for c = 1, 2 do
          slide[c]:set_value(s.v[c] & 0xFF)
          yellow[c]:set_value(s.yellow == c and 1 or 0)
          orange[c]:set_value(s.orange == c and 1 or 0)
        end
      end
    end
    return 0xFF
  end),
}
