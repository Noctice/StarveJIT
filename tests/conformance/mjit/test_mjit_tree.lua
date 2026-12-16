-- Exercise the guarded traversal on ordinary source, compiled and stripped chunks.
-- The names differ from the game. Recognition depends on the instructions.
local function save(self)
    self.previous = self.state
    if self.children then
        for _, child in pairs(self.children) do child:visit() end
    end
end
local class = {visit = save}
class.__index = class
local function node(children)
    return setmetatable({state="new", previous="old", children=children},class)
end
local a,b,c = node(),node(),node()
local root = node({a,node({b,c})})
local function warm()
    for i=1,64 do
        a.state = i % 2 == 0 and "even" or "odd"
        root:visit()
        assert(a.previous == a.state and c.previous == c.state)
    end
end
if starvejit then starvejit.off(warm) end
warm()
local ok, util = pcall(require, "starvejit.util")
if ok and util.mjitstats then
    local stats = util.mjitstats()
    if stats.enabled and os.getenv("EXPECT_TREE")=="1" then
        assert(stats.tree_nodes and stats.tree_nodes >= 5, "missing tree optimization")
    end
end

-- Discover a late override before any write. Running a prefix twice would
-- expose the new state to the observer instead of the original one.
local seen = 0
function b:visit()
    assert(a.previous == "prefix" and c.previous == "new")
    seen = seen + 1
    a.state, c.state = "edited", "suffix"
end
a.state = "prefix"
root:visit()
assert(seen == 1 and a.previous == "prefix" and c.previous == "suffix")
b.visit = nil
local other = {visit=function(self) seen=seen+1 end}
other.__index = other
setmetatable(b, other)
root:visit()
assert(seen == 2)
setmetatable(b, class)

-- The children lookup can invoke a class metatable or a __newindex handler.
local reads, writes = 0, 0
setmetatable(class, {__index=function(_, k)
    assert(k=="children")
    reads = reads+1
end})
root:visit()
assert(reads==3)
setmetatable(class,nil)
class.__newindex = function(t,k,v)
    writes=writes+1
    rawset(t,k,v)
end
b.previous=nil
root:visit()
assert(writes==1 and b.previous==b.state)
class.__newindex=nil

local custom = 0
local env = setmetatable({pairs=function(t)
    custom=custom+1
    return next, t, nil
end}, {__index=_G})
local old = getfenv(save)
setfenv(save,env)
root:visit()
assert(custom==2)
setfenv(save,old)
local called = 0
debug.sethook(function()
    if debug.getinfo(2, "f").func == save then called=called+1 end
end, "c")
root:visit()
debug.sethook()
assert(called==5, "lost calls: "..called)

local wide = {}
for i=1,240 do wide[i]=node() end
wide.extra = node()
node(wide):visit()
assert(wide[240].previous=="new" and wide.extra.previous=="new")
local holes = {[0]=node(),[3]=node(),[7]=node()}
node(holes):visit()
assert(holes[0].previous=="new" and holes[3].previous=="new" and holes[7].previous=="new")
local partial = node({node(),17})
assert(not pcall(save,partial))
assert(partial.previous=="new" and partial.children[1].previous=="new")
for i=1,40 do
    b.state = "alive" .. i
    root:visit()
    collectgarbage("step",10)
    assert(b.previous==b.state)
end
print("MJIT_TREE_OK")
