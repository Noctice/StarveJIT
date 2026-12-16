-- Keep the caller interpreted so its own compilation cannot mask a stale entry.
local stats = require("starvejit.util").mjitstats
local function read(t) return t.x + 1 end
local t = {x=2}
local function exercise()
  for i=1,25 do assert(read(t)==3) end
end
starvejit.off(exercise)
local before = stats().compiled
exercise()
local warm = stats().compiled
assert(warm > before)
starvejit.off(read)
exercise()
assert(stats().compiled == warm)
starvejit.on(read)
exercise()
local rearmed = stats().compiled
assert(rearmed > warm)
starvejit.flush(read)
exercise()
assert(stats().compiled > rearmed)
print("MJIT_REARM_OK")
