dbg.go_home(); dbg.clear(60); dbg.mild_season(); dbg.set_phase("day")
dbg.guard_spare = { pigman=true, spider=true, hound=true, bee=true, spiderden=true }
local p = dbg.player()
if p.components.health then p.components.health:SetInvincible(true) end
p:AddTag("notarget")
local px, py, pz = p.Transform:GetWorldPosition()
math.randomseed(1337)
local spawned = {}
local function ring(prefab, n, r0, r1, fn)
  local measure = rawget(_G, "_sj_measure")
  local started = measure and measure.record_ring and measure.clock()
  for i = 1, n do
    local a = (i/n)*math.pi*2 + (i%7)*0.03
    local r = r0 + ((i*37)%100)/100*(r1-r0)
    local e = SpawnPrefab(prefab)
    if e then
      e.Transform:SetPosition(px + math.cos(a)*r, 0, pz + math.sin(a)*r)
      if e.components.health then e.components.health:SetInvincible(true) end
      if fn then fn(e) end
      spawned[#spawned+1] = e
    end
  end
  if started then measure.record_ring(prefab, n, started) end
end
ring("pigman", 160, 6, 22)
ring("spider", 160, 6, 22)
ring("hound", 80, 7, 23)
ring("bee", 150, 5, 24)
ring("butterfly", 150, 4, 24)
ring("rabbit", 120, 8, 25)
ring("berrybush", 100, 5, 22)
ring("firepit", 60, 6, 20, function(e) if e.components.fueled then e.components.fueled:SetPercent(1) end end)
ring("firesuppressor", 40, 8, 22, function(e) if e.components.machine and not e.components.machine:IsOn() then e.components.machine:TurnOn() end end)
ring("spiderden", 40, 9, 24)
rawset(_G, "_sj_s1060", spawned)
return #spawned
