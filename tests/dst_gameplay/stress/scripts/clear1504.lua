dbg.guard_spare = {}
local prev = rawget(_G, "_sj_s1504") or {}
for i = 1, #prev do
  if prev[i] and prev[i]:IsValid() then prev[i]:Remove() end
end
rawset(_G, "_sj_s1504", nil)
rawset(_G, "_sj_s1504_turrets", nil)
rawset(_G, "_sj_s1504_catapults", nil)
local p = dbg.player()
if p then
  p:RemoveTag("notarget")
  if p.components.health then p.components.health:SetInvincible(false) end
end
dbg.clear(70)
collectgarbage("collect")
return "cleaned"
