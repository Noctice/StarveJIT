-- Optional diagnostic pass. A snowball's OnHitSnow creates splash_snow_fx
-- immediately before applying protection. Leave the projectile callback intact.
local p, world = _sj_measure, TheWorld
local mark = starvejit.profiler.mark
p.rings = {}
function p.record_ring(prefab, count, started)
    p.rings[prefab] = {count=count, elapsed_ms=p.clock()-started}
end
local function spawned(_, e)
    if e and e.prefab == "splash_snow_fx" then mark("stress.impact") end
end
local function freeze() mark("stress.freeze") end
local function unfreeze() mark("stress.unfreeze") end
local previous = p.close
local watch = {}
world:ListenForEvent("entity_spawned", spawned)
function p.watch_freeze()
    for _,e in ipairs(_sj_s1060) do
        if e.components.freezable then
            watch[#watch+1] = e
            e:ListenForEvent("freeze", freeze)
            e:ListenForEvent("unfreeze", unfreeze)
        end
    end
    return #watch
end
function p.close()
    world:RemoveEventCallback("entity_spawned", spawned)
    for _,e in ipairs(watch) do
        if e:IsValid() then
            e:RemoveEventCallback("freeze", freeze)
            e:RemoveEventCallback("unfreeze", unfreeze)
        end
    end
    previous()
end
return true
