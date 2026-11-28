-- fake_mame.lua -- just enough of MAME's Lua for dump.lua, around the
-- made-up board of selftest.desc (the same board as model.c), run by
-- lua_host: lua_host fake_mame.lua DUMP.LUA
--
-- Like MAME it calls frame_done once at time 0 first (as -debug does), runs
-- the autoboot script twice (as a soft reset does), and goes on for a frame
-- after exit (as MAME runs on a little), so dump.lua's guards are tested.
local dumplua = arg[1]
local frame_cbs = {}
local exited = false
local now = { seconds = 0, attoseconds = 0 }
local function time_of(s, a)
  return { seconds = s, attoseconds = a, as_double = function(self) return self.seconds + self.attoseconds * 1e-18 end }
end

local function space(with_range)
  local mem, taps = {}, {}
  local s = { mem = mem }
  function s:read_u8(a) return mem[a] or 0 end
  if with_range then
    function s:read_range(first, last, width)
      assert(width == 8)
      local t = {}
      for a = first, last do t[#t + 1] = string.char(mem[a] or 0) end
      return table.concat(t)
    end
  end
  function s:install_write_tap(first, last, name, cb)
    local h = { first = first, last = last, name = name, cb = cb }
    taps[#taps + 1] = h
    return h
  end
  function s:write_u8(a, v)             -- a CPU's write: the taps see it
    for _, h in ipairs(taps) do
      if a >= h.first and a <= h.last then
        local r = h.cb(a, v, 0xff)
        assert(r == nil, "a tap returned a value (MAME would write it)")
      end
    end
    mem[a] = v
  end
  return s
end

local main_space, snd_space = space(true), space(false)
local regs = { main = { PC = 0, A = 0, CC = 0 }, snd = { PC = 0, SP = 0 } }
local function state(t)
  local st = {}
  for k in pairs(t) do st[k] = setmetatable({}, { __index = function(_, f) if f == "value" then return t[k] end end }) end
  return st
end
local pal = {}
local fields = {}
local function field(mask)
  local f = { mask = mask, v = 0 }
  function f:set_value(v) self.v = v end
  fields[#fields + 1] = f
  return f
end
local in0_fields = { ["P1 Button 1"] = field(0x01), ["P1 Button 2"] = field(0x02), ["Coin 1"] = field(0x80) }
local function in0()
  local v = 0
  for _, f in pairs(in0_fields) do if f.v ~= 0 then v = v | f.mask end end
  return v
end
local W, H = 6, 4
local cur = 0                           -- the frame running

manager = { machine = {
  devices = {
    [":maincpu"] = { spaces = { program = main_space }, state = state(regs.main) },
    [":audiocpu"] = { spaces = { program = snd_space }, state = state(regs.snd) },
  },
  memory = { shares = { [":palette"] = { read_u8 = function(_, a) return pal[a] or 0 end } } },
  ioport = { ports = { [":IN0"] = { fields = in0_fields } } },
  screens = { [":screen"] = { pixels = function()
    local t = {}
    for y = 0, H - 1 do
      for x = 0, W - 1 do
        t[#t + 1] = string.char((x * y + cur) & 0xff, (y * 40) & 0xff, (cur + x) & 0xff, 0xff)   -- B G R A
      end
    end
    return table.concat(t), W, H
  end } },
  exit = function() exited = true end,
} }
setmetatable(manager.machine, { __index = function(_, k) if k == "time" then return time_of(now.seconds, now.attoseconds) end end })
emu = { register_frame_done = function(cb) frame_cbs[#frame_cbs + 1] = cb return { cb = cb } end }

dofile(dumplua)
dofile(dumplua)                         -- (a soft reset: the guard keeps it to one set-up)
assert(#frame_cbs == 1, "dump.lua set up " .. #frame_cbs .. " times")
local function frame_done() for _, cb in ipairs(frame_cbs) do cb() end end

frame_done()                            -- (-debug's call at time 0)
local f = 0
local after_exit = 0
while after_exit < 2 do
  f = f + 1
  cur = f
  -- the frame runs: the sound CPU's writes, then the state at its end
  for k = 0, 4 do
    now.seconds, now.attoseconds = f - 1, (k + 1) * 1000 + f
    local a = k < 4 and 0x4000 + k or 0x4010
    snd_space:write_u8(a, (f * 11 + k) & 0xff)
  end
  for i = 0, 255 do main_space.mem[i] = (f * 7 + i * 13 + in0()) & 0xff end
  for i = 0, 15 do main_space.mem[0x8000 + i] = ((f + i) ~ 0x5a) & 0xff end
  for i = 0, 63 do snd_space.mem[i] = (f * 3 + i) & 0xff end
  for i = 0, 15 do pal[i] = (f * 5 + i * 17) & 0xff end
  regs.main.PC, regs.main.A, regs.main.CC = (0x1000 + f * 3) & 0xffff, f & 0xff, 0x50 | (f & 0x0f)
  regs.snd.PC, regs.snd.SP = 0x2000 + f, 0x83ff - (f & 0xff)
  now.seconds, now.attoseconds = f, 0
  frame_done()
  if f == 3 then frame_done() end       -- (a second call at the same time is no frame)
  if exited then after_exit = after_exit + 1 end
end
print(string.format("fake_mame: exit asked at frame %d, one more frame run", f - 1))
