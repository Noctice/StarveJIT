-- Run separately from the timed capture. Both searches occur in one callback.
local p = dbg.player()
local x, y, z = p.Transform:GetWorldPosition()
local first = TheSim:FindEntities(x, y, z, 45)
local second = TheSim:FindEntities(x, y, z, 45)
local seen, duplicates, mismatches, present = {}, 0, 0, 0
for i, e in ipairs(first) do
    if seen[e] then duplicates = duplicates + 1 end
    seen[e] = true
    if second[i] ~= e then mismatches = mismatches + 1 end
end
for _, e in ipairs(_sj_s1504) do
    if seen[e] then present = present + 1 end
end
return {first=#first, second=#second, duplicates=duplicates,
        mismatches=mismatches, present=present}
