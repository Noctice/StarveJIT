-- Diagnostic only. Install before the spawn callback returns, so a removal
-- during warmup is visible. Never wake, replace or re-register a butterfly.
local pop = ...
local measure = assert(rawget(_G, "_sj_measure"))
local x, _, z = dbg.player().Transform:GetWorldPosition()
local report = {start=GetTick(), watched=0, sleeps=0, removals={}}
local last_sleep, last_drop = {}, {}
report.expirations, report.inactive = {}, {}

-- A catapult can stay powered while its active_time timer runs out.
-- Record the target history without keeping it awake or restarting the timer.
local function drop(inst)
    last_drop[inst] = GetTick() - report.start
end

local function target(inst)
    last_drop[inst] = nil
end

local function timer(inst, data)
    if data and data.name == "active_time" then
        table.insert(report.expirations, {
            guid=inst.GUID, tick=GetTick()-report.start,
            dropped_tick=last_drop[inst], powered=inst:IsPowered(),
        })
    end
end

local function sleep(inst)
    report.sleeps = report.sleeps + 1
    last_sleep[inst] = GetTick() - report.start
end

local function wake(inst)
    last_sleep[inst] = nil
end

local function removed(inst)
    local a, _, b = inst.Transform:GetWorldPosition()
    local event = {
        guid=inst.GUID, tick=GetTick()-report.start, sleep_tick=last_sleep[inst],
        asleep=inst:IsAsleep(), distance=math.sqrt((a-x)^2+(b-z)^2),
        cause="unknown",
    }
    -- Require both the matching sleep event and Klei's removal call site.
    -- The line is specific to DST 765779. Never infer the cause from range.
    if event.asleep and event.sleep_tick and debug and debug.getinfo then
        for level=2,18 do
            local frame = debug.getinfo(level, "Sl")
            if not frame then break end
            if frame.currentline == 103 and frame.source and
               frame.source:match("scripts/components/butterflyspawner%.lua$") then
                event.cause = "butterflyspawner.AutoRemoveTarget"
                event.source = "components/butterflyspawner.lua:103"
                break
            end
        end
    end
    table.insert(report.removals, event)
end

local function detach()
    for _, inst in ipairs(pop) do
        if inst.prefab == "butterfly" and inst:IsValid() then
            inst:RemoveEventCallback("entitysleep", sleep)
            inst:RemoveEventCallback("entitywake", wake)
            inst:RemoveEventCallback("onremove", removed)
        elseif inst.prefab == "winona_catapult" and inst:IsValid() then
            inst:RemoveEventCallback("droppedtarget", drop)
            inst:RemoveEventCallback("newcombattarget", target)
            inst:RemoveEventCallback("timerdone", timer)
            if not inst:IsActiveMode() then table.insert(report.inactive, inst.GUID) end
        end
    end
    measure.stop_loss = nil
    report.stop = GetTick()
    return report
end

measure.stop_loss = detach
for _, inst in ipairs(pop) do
    if inst.prefab == "butterfly" and inst:IsValid() then
        inst:ListenForEvent("entitysleep", sleep)
        inst:ListenForEvent("entitywake", wake)
        inst:ListenForEvent("onremove", removed)
        report.watched = report.watched + 1
    elseif inst.prefab == "winona_catapult" and inst:IsValid() then
        inst:ListenForEvent("droppedtarget", drop)
        inst:ListenForEvent("newcombattarget", target)
        inst:ListenForEvent("timerdone", timer)
    end
end
