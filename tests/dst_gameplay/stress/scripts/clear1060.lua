dbg.guard_spare = {}
local prev = rawget(_G, "_sj_s1060") or {}
for i=1,#prev do if prev[i] and prev[i]:IsValid() then prev[i]:Remove() end end
rawset(_G, "_sj_s1060", nil)
local p = dbg.player()
if p then
  p:RemoveTag("notarget")
  if p.components.health then p.components.health:SetInvincible(false) end
end
dbg.clear(60)
collectgarbage("collect")
return "cleaned"
