-- Diagnostic run only. Track all replicated entities with a transform, including
-- spawns during the capture. Never bridge an off-screen interval or a respawn.
local p = _sj_measure
local active, all, frames = {}, {}, {}
local world = TheWorld
local function add(_, e)
    if e and e.Transform and e.Network and not active[e] then
        local a = {name=e.prefab or "unknown", changes=0, pixels=0, elapsed=0,
                   travel=0, squares=0, gap=0, maximum=0, intervals=0}
        active[e] = a
        all[#all+1] = a
    end
end
for _,e in pairs(Ents) do add(nil,e) end
world:ListenForEvent("entity_spawned", add)
local oldclose = p.close
function p.close()
    world:RemoveEventCallback("entity_spawned",add)
    oldclose()
end
local oldstop = p.stop
function p.stop()
    world:RemoveEventCallback("entity_spawned",add)
    return oldstop()
end
local sqrt, floor = math.sqrt, math.floor
function p.position(t)
    local start = p.clock()
    local w,h = TheSim:GetScreenSize()
    local checked,seen,changes,pixels = 0,0,0,0
    for e,a in pairs(active) do
        if e:IsValid() then
            checked = checked+1
            local x,y,z = e.Transform:GetWorldPosition()
            local u,v = TheSim:GetScreenPos(x,y,z)
            if u>=0 and v>=0 and u<w and v<h and e.entity:IsVisible() then
                seen = seen+1
                u,v = floor(u),floor(v)
                if a.t then
                    a.gap = math.max(a.gap,t-(a.last or a.t))
                    a.intervals = a.intervals+1
                    a.elapsed = a.elapsed+t-a.t
                    if a.u~=u or a.v~=v then
                        pixels = pixels+1
                        a.pixels = a.pixels+1
                    end
                    if x~=a.x or y~=a.y or z~=a.z then
                        local dx,dy,dz = x-a.x,y-a.y,z-a.z
                        local d2 = dx*dx+dy*dy+dz*dz
                        local d = sqrt(d2)
                        a.travel = a.travel+d
                        a.squares = a.squares+d2
                        a.maximum = math.max(a.maximum,d)
                        a.changes = a.changes+1
                        changes = changes+1
                        a.last = t
                    end
                end
                a.last = a.last or t
                a.x,a.y,a.z,a.u,a.v,a.t = x,y,z,u,v,t
            else
                a.t,a.last = nil,nil
            end
        else
            active[e] = nil
        end
    end
    frames[#frames+1] = {t,checked,seen,changes,pixels,p.clock()-start}
end
function p.visible_size() return {entities=#all,frames=#frames} end
function p.visible_rows(which,i)
    local result = {}
    local data = which=="entities" and all or frames
    for j=i,math.min(i+99,#data) do
        local a = data[j]
        if which=="entities" then
            result[#result+1] = string.format("%s,%d,%.4f,%d,%d,%.10g,%.10g,%.4f,%.10g",
                a.name,a.intervals,a.elapsed,a.changes,a.pixels,a.travel,a.squares,a.gap,a.maximum)
        else
            result[#result+1] = string.format("%.4f,%d,%d,%d,%d,%.4f",unpack(a))
        end
    end
    return table.concat(result,";")
end
return true
