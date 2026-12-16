local list = rawget(_G, "_sj_s1504") or {}
local turrets = rawget(_G, "_sj_s1504_turrets") or {}
local cats = rawget(_G, "_sj_s1504_catapults") or {}
local alive, fighting = 0, 0
local missing = {}
for i = 1, #list do
  local e = list[i]
  if e and not e:IsValid() then missing[#missing+1]=e.prefab or "unknown" end
  if e and e:IsValid() then
    alive = alive + 1
    if e.components.combat and e.components.combat.target and e.components.combat.target:IsValid() then
      fighting = fighting + 1
    end
  end
end
-- A target can be invalidated between attacks. Count live targets and
-- independently check whether each group's combat cooldown has advanced.
local function combat_state(group)
    local targets, latest = 0, 0
    for _, e in ipairs(group) do
        local combat = e and e:IsValid() and e.components.combat
        if combat then
            if combat.target and combat.target:IsValid() then targets = targets + 1 end
            latest = math.max(latest, combat.laststartattacktime or 0)
        end
    end
    return targets, latest
end
local turret_targets, turret_time = combat_state(turrets)
local cat_targets, cat_time = combat_state(cats)
local powered, active = 0, 0
for _, e in ipairs(cats) do
    if e and e:IsValid() then
        if e.IsPowered and e:IsPowered() then powered = powered + 1 end
        if e.IsActiveMode and e:IsActiveMode() then active = active + 1 end
    end
end
return {
    alive=alive, missing=missing, tick=GetTick(), fighting=fighting,
    eyeturrets_with_target=turret_targets, eyeturrets_latest_cooldown=turret_time,
    catapults_powered=powered, catapults_active_mode=active,
    catapults_with_target=cat_targets, catapults_latest_cooldown=cat_time,
    phase=TheWorld and TheWorld.state and TheWorld.state.phase or "?",
}
