-- Track a small cohort by network ID without scanning Ents each frame.
local p=_sj_measure
local pigs,rows={},{}
local client=not TheWorld.ismastersim
local ids={}
if client then
    local px,_,pz=ThePlayer.Transform:GetWorldPosition()
    local w,h=TheSim:GetScreenSize()
    for _,e in ipairs(TheSim:FindEntities(px,0,pz,18,{"pig"})) do
        if e.prefab=="pigman" and e.Network then
            local x,y,z=e.Transform:GetWorldPosition()
            local u,v=TheSim:GetScreenPos(x,y,z)
            if u>0 and u<w and v>0 and v<h and e.entity:IsVisible() then
                pigs[#pigs+1]=e
                ids[#ids+1]=tostring(e.Network:GetNetworkID())
                if #pigs==12 then break end
            end
        end
    end
else
    local match=__MATCH__
    for _,e in ipairs(_sj_s1504) do
        if e.prefab=="pigman" and e:IsValid() then
            local id=tostring(e.Network:GetNetworkID())
            if match[id] then
                pigs[#pigs+1]=e
                ids[#ids+1]=id
            end
        end
    end
end
local w,h
if client then w,h=TheSim:GetScreenSize() end
function p.position(t)
    local r={t}
    for _,e in ipairs(pigs) do
        local visible=e:IsValid()
        local x,y,z
        if visible then x,y,z=e.Transform:GetWorldPosition() end
        if client and visible then
            local u,v=TheSim:GetScreenPos(x,y,z)
            visible=u>=0 and v>=0 and u<w and v<h and e.entity:IsVisible()
        end
        r[#r+1]=visible and x or false
        r[#r+1]=visible and z or false
    end
    rows[#rows+1]=r
end
function p.pigs(first)
    local result={}
    for i=first,math.min(first+79,#rows) do
        local r=rows[i]
        local s=string.format("%.3f",r[1])
        for j=2,#r,2 do
            s=s..(r[j] and string.format(",%.17g,%.17g",r[j],r[j+1]) or ",,")
        end
        result[#result+1]=s
    end
    return table.concat(result,";")
end
return ids
