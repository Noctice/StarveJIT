-- Disposable server only. The swap and restoration happen in one protected
-- callback, before the next update. No game function or script is replaced.
local original = assert(rawget(_G, "Ents"))
local result = {created=0, prior=0, wrong_target=0, valid=0, rebound=0}
local function one()
    local current, obj = {}
    local ok, why = pcall(function()
        rawset(_G, "Ents", current)
        obj = CreateEntity()
        local guid = obj.GUID
        result.created = result.created + 1
        if rawget(original, guid) then result.prior = result.prior + 1 end
        if current[guid] == obj then result.rebound = result.rebound + 1 end
        local tf = obj.entity:AddTransform()
        if tf and rawget(obj, "Transform") == tf then result.valid = result.valid + 1 end
        local shadow = rawget(original, guid)
        if shadow and rawget(shadow, "Transform") then
            result.wrong_target = result.wrong_target + 1
        end
    end)
    rawset(_G, "Ents", original)
    if obj then
        -- Even on the broken build, retire exactly the entity just created.
        local shadow = rawget(original, obj.GUID)
        if shadow and not obj.Transform then obj.Transform = shadow.Transform end
        rawset(original, obj.GUID, obj)
        obj:Remove()
    end
    if not ok then error(why) end
end

for i=1,64 do one() end
result.restored = rawget(_G, "Ents") == original
result.passed = result.restored and result.created == 64 and result.rebound == 64 and
                result.valid == 64 and result.prior == 0 and result.wrong_target == 0
return result
