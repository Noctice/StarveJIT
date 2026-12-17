-- Wall intervals include pacing. Linux os.clock measures process CPU time.
local old=rawget(_G, "_sj_measure")
if old then old.close() end
local sj=rawget(_G,"starvejit")
local client=not TheWorld.ismastersim
local function clock()
    if sj then return sj.profiler.clock_ns()/1e6 end
    return os.clock()*1000
end
local p={clock=clock}
rawset(_G, "_sj_measure", p)
local cmp,ent={},{}
ent.wallupdatecomponents={[cmp]=true}
WallUpdatingEnts[ent]=ent
local rec,frames,start,prev,balls,live,ticks,task
local snow=Prefabs.snowball.fn
local function watch(...)
    local e=snow(...)
    if rec and e then
        local b={born=clock()-start,changes=0,gap=0,visible_ms=0,windows=0}
        balls[#balls+1]=b
        live[e]=b
    end
    return e
end
function p.start(track,profile)
    frames,balls,live,ticks={},{},{},{}
    p.tick_markers=not client and profile or nil
    if not client then
        local mark=profile and sj.profiler.mark
        task=TheWorld:DoPeriodicTask(FRAMES,function()
            if rec then
                local t=clock()-start
                ticks[#ticks+1]={GetTick(),t}
                if mark then mark("stress.tick") end
                if p.position then p.position(t) end
            end
        end)
    end
    start=clock()
    prev=nil
    rec=true
    if track then Prefabs.snowball.fn=watch end
    return GetTick()
end
function cmp:OnWallUpdate(dt)
    if not rec then return end
    local now=clock()
    local t=now-start
    local hits=0
    for e,b in pairs(live) do
        if e:IsValid() then
            if client then
                local x,y,z=e.Transform:GetWorldPosition()
                local u,v=TheSim:GetScreenPos(x,y,z)
                local w,h=TheSim:GetScreenSize()
                if u>=0 and v>=0 and u<w and v<h and e.entity:IsVisible() then
                    if b.visible then
                        b.visible_ms=b.visible_ms+t-b.visible
                        -- Include a stalled tail even if there is no next change.
                        b.gap=math.max(b.gap,t-b.last)
                    else
                        b.windows=b.windows+1
                    end
                    if not b.visible or b.x~=x or b.y~=y or b.z~=z then
                        if b.visible then
                            b.changes=b.changes+1
                        end
                        b.first=b.first or t
                        b.last=t
                        b.x,b.y,b.z=x,y,z
                    end
                    b.visible=t
                else
                    b.visible=nil
                end
            end
        else
            hits=hits+1
            b.removed=t
            live[e]=nil
        end
    end
    if prev and client and p.position then p.position(t) end
    if prev then frames[#frames+1]={t,dt*1000,now-prev,GetTick(),hits} end
    prev=now
end
function p.close()
    if p.stop_loss then p.stop_loss() end
    rec=false
    if task then task:Cancel() task=nil end
    if Prefabs.snowball.fn==watch then Prefabs.snowball.fn=snow end
    WallUpdatingEnts[ent]=nil
    rawset(_G,"_sj_measure",nil)
end
function p.stop()
    rec=false
    if task then task:Cancel() task=nil end
    if Prefabs.snowball.fn==watch then Prefabs.snowball.fn=snow end
    return {ticks=#ticks,frames=#frames,balls=#balls,tick=GetTick(),tick_markers=p.tick_markers}
end
function p.rows(first,last)
    local out={}
    for i=first,math.min(last,#frames) do
        out[#out+1]=string.format("%.6f,%.6f,%.6f,%d,%d",unpack(frames[i]))
    end
    return table.concat(out,";")
end
function p.ticks(i,j)
    local out={}
    for k=i,math.min(j,#ticks) do out[#out+1]=string.format("%d,%.6f",unpack(ticks[k])) end
    return table.concat(out,";")
end
function p.balls(i,j) return {unpack(balls,i,math.min(j,#balls))} end
local method
if sj then
    local ok, util = pcall(require, "starvejit.util")
    if ok and type(util.mjitstats)=="function" then method=util.mjitstats() end
end
return {jit=sj and sj.status() or false,method=method,vm=sj and sj.version or _VERSION,
        clock=sj and "monotonic" or client and "msvcrt" or "process_cpu",
        mods=ModManager:GetEnabledModNames(),tick=GetTick()}
