-- Diagnostic pass only. Check every replicated transform across the client's
-- network phase, before WallUpdate, physics and animation run. No distance cutoff.
local p = _sj_measure
local clock = p.clock
local active, all, frames = {}, {}, {}
local world = TheWorld
local function add(_, e)
    if e and e.Network and e.Transform and not active[e] then
        local a = {count=0, longest=0, first=0, last=0, name=e.prefab or "unknown"}
        active[e] = a
        all[#all+1] = a
    end
end
for _,e in pairs(Ents) do add(nil,e) end
world:ListenForEvent("entity_spawned", add)
local start, before, ready = clock(), 0, false
local function observe(entering)
    local t = clock()-start
    if entering then
        for e,a in pairs(active) do
            if e:IsValid() then
                a.x,a.y,a.z = e.Transform:GetWorldPosition()
            else
                active[e] = nil
            end
        end
        ready = true
        before = clock()-start-t
    elseif ready then
        ready = false
        local changed, checked, added, removed = 0,0,0,0
        for e,a in pairs(active) do
            if not e:IsValid() then
                active[e] = nil
                removed = removed+1
            elseif not a.x then
                added = added+1
            else
                checked = checked+1
                local x,y,z = e.Transform:GetWorldPosition()
                if x~=a.x or y~=a.y or z~=a.z then
                    changed = changed+1
                    if a.count>0 then
                        a.longest = math.max(a.longest,t-a.last)
                    else
                        a.first = t
                    end
                    a.last = t
                    a.count = a.count+1
                end
            end
        end
        frames[#frames+1] = {t,checked,changed,added,removed,before+clock()-start-t}
    end
end
local oldclose = p.close
function p.close()
    world:RemoveEventCallback("entity_spawned",add)
    oldclose()
end
function p.network_size()
    world:RemoveEventCallback("entity_spawned",add)
    return {frames=#frames,entities=#all,unpaired=ready}
end
function p.network_rows(which,i)
    local out = {}
    local data = which=="entities" and all or frames
    for k=i,math.min(i+159,#data) do
        local r = data[k]
        if which=="entities" then
            out[#out+1] = string.format("%s,%d,%.4f,%.4f,%.4f",r.name,r.count,r.first,r.last,r.longest)
        else
            out[#out+1] = string.format("%.4f,%d,%d,%d,%d,%.4f",unpack(r))
        end
    end
    return table.concat(out,";")
end
return starvejit.profiler.start({sample_us=0,zones=true,vm=false,frames=true,
    alloc_bytes=0,min_zone_ns=0,max_events=1000000,network_observer=observe})
