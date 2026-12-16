local missing={}
local n,lit,on,frozen=0,0,0,0
for _,e in ipairs(rawget(_G,"_sj_s1060") or {}) do
    if not e:IsValid() then missing[#missing+1]=e.prefab or "unknown" end
    if e:IsValid() then
        n=n+1
        if e.prefab=="firepit" and e.components.burnable:IsBurning() then lit=lit+1 end
        if e.prefab=="firesuppressor" and e.components.machine:IsOn() then on=on+1 end
        if e.components.freezable and e.components.freezable:IsFrozen() then frozen=frozen+1 end
    end
end
return {missing=missing,alive=n,lit=lit,on=on,frozen=frozen,tick=GetTick()}
