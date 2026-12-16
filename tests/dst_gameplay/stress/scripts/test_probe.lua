-- Run under Lua 5.1 or StarveJIT. Mock only the client interfaces used by
-- scripts/probe.lua and scripts/visible.lua.
local SCRIPT_DIR = debug.getinfo(1, "S").source:match("^@(.*/)") or ""
local ms, x, visible = 0, 0, true
starvejit = {profiler={clock_ns=function() return ms*1e6 end},status=function() return true end}
ModManager = {GetEnabledModNames=function() return {} end}
TheWorld = {ListenForEvent=function() end,RemoveEventCallback=function() end}
TheSim = {GetScreenSize=function() return 800,600 end,
          GetScreenPos=function(_,a) return a,100 end}
local ball = {
    Network={}, prefab="snowball",
    IsValid=function() return true end,
    entity={IsVisible=function() return visible end},
    Transform={GetWorldPosition=function() return x,0,0 end},
}
local spawn = function() return ball end
Prefabs,Ents,WallUpdatingEnts = {snowball={fn=spawn}},{ball},{}
function GetTick() return 1 end
dofile(SCRIPT_DIR .. "probe.lua")
dofile(SCRIPT_DIR .. "visible.lua")
local p = _sj_measure
local cmp = next(next(WallUpdatingEnts).wallupdatecomponents)
p.start(true)
Prefabs.snowball.fn()
local function frame(t,pos,shown)
    ms,x,visible=t,pos,shown
    cmp:OnWallUpdate(.02)
end
frame(0,1,true)
frame(20,1,true)
frame(40,2,true)
frame(1040,2,false)
frame(1080,3,true)
frame(1100,4,true)
frame(1200,4,true)
local stop = p.stop()
local b = p.balls(1,1)[1]
assert(stop.frames==6 and stop.balls==1)
assert(b.changes==2 and b.windows==2 and b.visible_ms==160 and b.gap==100)
local row = p.visible_rows("entities",1)
assert(row:match("^snowball,3,140%.0000,2,2,2,2,100%.0000,1$"),row)
p.close()
assert(Prefabs.snowball.fn==spawn and not next(WallUpdatingEnts))
print("PROBE_OK")

-- The server marks scheduled ticks only when profiling was requested.
local marks, callback, cancelled = 0
TheWorld.ismastersim = true
FRAMES = 1/30
starvejit.profiler.mark = function(name)
    assert(name=="stress.tick")
    marks=marks+1
end
function TheWorld:DoPeriodicTask(dt, fn)
    assert(dt==FRAMES)
    callback=fn
    return {Cancel=function() cancelled=true end}
end
for _,profile in ipairs({false,true}) do
    cancelled=false
    dofile(SCRIPT_DIR .. "probe.lua")
    _sj_measure.start(false,profile)
    callback()
    callback()
    assert(_sj_measure.stop().ticks==2 and cancelled)
    callback()
    assert(marks==(profile and 2 or 0))
    _sj_measure.close()
end
print("TICK_PROBE_OK")

-- Distinguish an actual spawner removal from an unrelated removal at the
-- same range. A wake between the two events must clear the sleep record.
local tick = 0
function GetTick() return tick end
local function butterfly(id)
    local listeners = {}
    return {
        GUID=id, prefab="butterfly", events=listeners,
        IsValid=function() return true end, IsAsleep=function() return true end,
        Transform={GetWorldPosition=function() return 77,0,0 end},
        ListenForEvent=function(_, name, fn) listeners[name]=fn end,
        RemoveEventCallback=function(_, name, fn)
            assert(listeners[name]==fn)
            listeners[name]=nil
        end,
    }
end
local a,b,c = butterfly(1),butterfly(2),butterfly(3)
dbg={player=function() return a end}
a.Transform.GetWorldPosition=function() return 0,0,0 end
dofile(SCRIPT_DIR .. "probe.lua")
local watch = assert(loadfile(SCRIPT_DIR .. "watch_loss.lua"))
local remove = assert(loadstring(string.rep("\n",102).."local e=... e.events.onremove(e)",
                                 "@scripts/components/butterflyspawner.lua"))
local cat = butterfly(4)
cat.prefab = "winona_catapult"
cat.IsActiveMode = function() return false end
cat.IsPowered = function() return true end
watch({a,b,c,cat})
cat.events.droppedtarget(cat)
cat.events.newcombattarget(cat)
cat.events.timerdone(cat,{name="boost"})
tick=631
cat.events.droppedtarget(cat)
for _,inst in ipairs({a,b,c}) do inst.events.entitysleep(inst) end
a.events.entitywake(a)
tick=632
remove(a)
remove(b)
c.events.onremove(c)
cat.events.timerdone(cat,{name="active_time"})
local report = _sj_measure.stop_loss()
assert(#report.expirations==1 and report.expirations[1].dropped_tick==631)
assert(report.inactive[1]==4 and report.expirations[1].guid==4 and not next(cat.events))
assert(report.watched==3 and report.sleeps==3 and #report.removals==3)
assert(report.removals[1].cause=="unknown" and report.removals[3].cause=="unknown")
local event = report.removals[2]
assert(event.cause=="butterflyspawner.AutoRemoveTarget" and event.guid==2)
assert(event.sleep_tick==631 and event.tick==632 and event.distance==77)
assert(not next(a.events) and not next(b.events) and not next(c.events))
watch({a})
_sj_measure.close()
assert(not next(a.events))
print("LOSS_PROBE_OK")
