dbg.go_home(); dbg.clear(70); dbg.mild_season(); dbg.set_phase("day")
dbg.guard_spare = {
  pigman=true, merm=true, spider=true, spider_warrior=true,
  hound=true, killerbee=true, bee=true,
  eyeturret=true, winona_catapult=true, winona_battery_high=true,
}
local p = dbg.player()
if p.components.health then p.components.health:SetInvincible(true) end
p:AddTag("notarget")
local px, py, pz = p.Transform:GetWorldPosition()
math.randomseed(2026)

local spawned = {}
local center_targets = {}
local turrets = {}
local catapults = {}

local function ring(prefab, n, r0, r1, fn)
  for i = 1, n do
    local a = (i / n) * math.pi * 2 + (i % 7) * 0.031
    local r = r0 + ((i * 37) % 100) / 100 * (r1 - r0)
    local e = SpawnPrefab(prefab)
    if e then
      e.Transform:SetPosition(px + math.cos(a) * r, 0, pz + math.sin(a) * r)
      if e.components.health then e.components.health:SetInvincible(true) end
      if fn then fn(e, i) end
      spawned[#spawned + 1] = e
    end
  end
end

local function reg_target(e)
  center_targets[#center_targets + 1] = e
end

local function make_sturdy(e)
  if e.components.workable then e.components.workable:SetWorkable(false) end
end

-- 1) Multi-faction invincible brawl in inner arena (r = 3..14)
ring("pigman", 156, 3, 14)
ring("merm", 156, 3, 14, reg_target)
ring("spider", 156, 3, 13, reg_target)
ring("spider_warrior", 94, 3, 13, reg_target)
ring("hound", 94, 4, 14, reg_target)
ring("killerbee", 125, 3, 15)

-- 2) Sustained turrets & batteries (zero ammo/fuel decay, zero freeze)
-- Catapults at r=12..14 -> center targets are ~8..15 units away (inside [MIN=6, MAX=15])
ring("winona_catapult", 38, 12, 14, function(e)
  make_sturdy(e)
  catapults[#catapults + 1] = e
end)
-- Ten G.E.M.erators on the outer ring. Each catapult also receives initial power.
ring("winona_battery_high", 10, 13, 13, function(e)
  make_sturdy(e)
  if e.components.trader then
    for _ = 1, 3 do
      local gem = SpawnPrefab("bluegem")
      if gem then
        e.components.trader:AcceptGift(p, gem)
      end
    end
  end
end)
-- Eyeturrets at r=10..15 -> EYETURRET_RANGE = 15 (keep range 18)
ring("eyeturret", 50, 10, 15, function(e)
  make_sturdy(e)
  turrets[#turrets + 1] = e
end)

-- 3) High-churn daytime critters (r = 4..24)
ring("butterfly", 156, 4, 24)
ring("bee", 125, 5, 24)
ring("rabbit", 94, 6, 24)

-- 4) Permanent megabase fires & static obstacles (never extinguish, fixed count)
ring("dragonflyfurnace", 50, 8, 22, make_sturdy)
ring("berrybush", 125, 6, 23)
ring("flower", 75, 5, 24)

-- Engage all turrets & catapults against inner-arena invincible mobs
local function pick_target_for(src, min_d, max_d, idx)
  local sx, _, sz = src.Transform:GetWorldPosition()
  local nt = #center_targets
  if nt == 0 then return nil end
  local min_sq, max_sq = min_d * min_d, max_d * max_d
  for step = 0, nt - 1 do
    local cand = center_targets[((idx * 13 + step) % nt) + 1]
    if cand and cand:IsValid() then
      local cx, _, cz = cand.Transform:GetWorldPosition()
      local dx, dz = cx - sx, cz - sz
      local dsq = dx * dx + dz * dz
      if dsq >= min_sq and dsq <= max_sq then
        return cand
      end
    end
  end
  return center_targets[(idx % nt) + 1]
end

for i, cat in ipairs(catapults) do
  if cat.AddBatteryPower then cat:AddBatteryPower(600) end
  cat:PushEvent("activewakeup", { doer = p })
  local tgt = pick_target_for(cat, 7, 14.5, i)
  if tgt and cat.components.combat then
    cat.components.combat:SetTarget(tgt)
    if tgt.components.combat then
      tgt.components.combat:SetTarget(cat)
    end
  end
end

for i, et in ipairs(turrets) do
  local tgt = pick_target_for(et, 2, 14.5, i + 7)
  if tgt and et.components.combat then
    et.components.combat:SetTarget(tgt)
    if tgt.components.combat then
      tgt.components.combat:SetTarget(et)
    end
  end
end

-- Keep day phase from rolling into dusk/night during long runs
if TheWorld and TheWorld.state and TheWorld.state.phase ~= "day" then
  dbg.set_phase("day")
end

rawset(_G, "_sj_s1504", spawned)
rawset(_G, "_sj_s1504_turrets", turrets)
rawset(_G, "_sj_s1504_catapults", catapults)
return {
  spawned = #spawned,
  turrets = #turrets,
  catapults = #catapults,
  targets = #center_targets,
}
