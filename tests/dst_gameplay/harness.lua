-- StarveJIT DST Full-Gameplay & Story-Progression Test Harness
--
-- Designed primarily for live visible Server + Win64 Client execution under
-- `dst-debugger` (`dstd`), keeping the connected player's camera focused on
-- every scene so all client-server replication, RM3 NetVars, StateGraphs,
-- animations, and Win64 Client rendering are exercised end-to-end.
--
-- Strict DST compatibility:
--   * Never calls `debug.traceback` (which triggers DST's crash screen).
--   * Complies with `strict.lua` (all globals accessed via rawget/rawset).
--   * Suspends `dbg.keep` / `dbg.guard` while a scene runs so bosses/mobs
--     are not auto-deleted mid-fight, and restores them on cleanup.

local M = {}

local function g(name)
    return rawget(_G, name)
end

--------------------------------------------------------------------------
-- Minimal JSON encoder (fallback when DST's global `json` is absent)
--------------------------------------------------------------------------
local function json_escape(s)
    s = tostring(s)
    s = s:gsub("\\", "\\\\")
         :gsub('"', '\\"')
         :gsub("\b", "\\b")
         :gsub("\f", "\\f")
         :gsub("\n", "\\n")
         :gsub("\r", "\\r")
         :gsub("\t", "\\t")
         :gsub("[%z\1-\31]", function(c)
             return string.format("\\u%04x", string.byte(c))
         end)
    return '"' .. s .. '"'
end

local function json_encode_val(v, depth)
    depth = depth or 0
    if depth > 16 then return "null" end
    local tv = type(v)
    if v == nil then
        return "null"
    elseif tv == "boolean" then
        return v and "true" or "false"
    elseif tv == "number" then
        if v ~= v or v == math.huge or v == -math.huge then
            return "null"
        end
        return string.format("%.6g", v)
    elseif tv == "string" then
        return json_escape(v)
    elseif tv == "table" then
        local is_array = true
        local max_i = 0
        local count = 0
        for k in pairs(v) do
            count = count + 1
            if type(k) ~= "number" or k < 1 or math.floor(k) ~= k then
                is_array = false
                break
            end
            if k > max_i then max_i = k end
        end
        if is_array and max_i == count then
            local out = {}
            for i = 1, max_i do
                out[i] = json_encode_val(v[i], depth + 1)
            end
            return "[" .. table.concat(out, ",") .. "]"
        else
            local out = {}
            for k, val in pairs(v) do
                if type(k) == "string" or type(k) == "number" then
                    out[#out + 1] = json_escape(tostring(k)) .. ":" .. json_encode_val(val, depth + 1)
                end
            end
            table.sort(out)
            return "{" .. table.concat(out, ",") .. "}"
        end
    else
        return json_escape(tostring(v))
    end
end

local function encode_json(tbl)
    local dst_json = g("json")
    if dst_json ~= nil and type(dst_json.encode) == "function" then
        local ok, encoded = pcall(dst_json.encode, tbl)
        if ok and type(encoded) == "string" then
            return encoded
        end
    end
    return json_encode_val(tbl, 0)
end

--------------------------------------------------------------------------
-- State & idempotent print/error logger
--------------------------------------------------------------------------
local KEEP_PREFABS = {
    multiplayer_portal = true,
    multiplayer_portal_moonrock = true,
    multiplayer_portal_moonrock_constr = true,
    cave_entrance = true,
    cave_entrance_open = true,
    cave_exit = true,
    world = true,
    forest = true,
    cave = true,
    forest_network = true,
    cave_network = true,
    shard_network = true,
    player_classified = true,
}

local CLEAR_EXCLUDE_TAGS = { "player", "INLIMBO", "CLASSIFIED" }

local state = {
    scenes = {},          -- normalized list of { id, name, file, run }
    arena_x = nil,
    arena_z = nil,
    active = nil,         -- active scene execution record (cleared by cleanup_scene)
    running_task = nil,   -- active DoPeriodicTask handle
}

local function install_print_logger()
    local existing = rawget(_G, "_SJ_GAMEPLAY_LOGGER_CB")
    local cb = function(str)
        local active = state.active
        if active == nil or not active.capturing then return end
        local line = tostring(str or "")
        -- Ignore our own status prints
        if line:find("[SCENE-INFO]", 1, true) or line:find("[SJ-GAMEPLAY]", 1, true) then
            return
        end
        if line:find("LUA ERROR", 1, true)
            or line:find("Stale Component Reference", 1, true)
            or line:find("[dst-debugger] CRASH #", 1, true)
            or line:find("stack traceback:", 1, true)
        then
            active.engine_errors = active.engine_errors + 1
            if #active.error_lines < 16 then
                active.error_lines[#active.error_lines + 1] = line:sub(1, 300)
            end
        end
    end
    rawset(_G, "_SJ_GAMEPLAY_LOGGER_CB", cb)
    if existing == nil then
        local AddPrintLogger = g("AddPrintLogger")
        if type(AddPrintLogger) == "function" then
            AddPrintLogger(function(...)
                local fn = rawget(_G, "_SJ_GAMEPLAY_LOGGER_CB")
                if fn ~= nil then
                    pcall(fn, ...)
                end
            end)
        end
    end
end

install_print_logger()

--------------------------------------------------------------------------
-- Player & world helpers
--------------------------------------------------------------------------
local function get_live_player()
    local dbg = g("dbg")
    if dbg ~= nil and type(dbg.player) == "function" then
        local ok, p = pcall(dbg.player)
        if ok and p ~= nil and p:IsValid() then
            return p
        end
    end
    local AllPlayers = g("AllPlayers")
    if AllPlayers ~= nil then
        for i = 1, #AllPlayers do
            local p = AllPlayers[i]
            if p ~= nil and p:IsValid() then
                return p
            end
        end
    end
    return nil
end

local function teleport_entity(ent, x, y, z)
    if ent == nil or not ent:IsValid() then return end
    y = y or 0
    if ent.Physics ~= nil and y == 0 then
        ent.Physics:Teleport(x, 0, z)
    elseif ent.Transform ~= nil then
        ent.Transform:SetPosition(x, y, z)
    end
    if ent.Transform ~= nil and y ~= 0 then
        ent.Transform:SetPosition(x, y, z)
    end
end

local function empty_player_inventory(player)
    if player == nil or not player:IsValid() then return end
    local inv = player.components ~= nil and player.components.inventory or nil
    if inv == nil then return end
    local items = {}
    if inv.activeitem ~= nil then
        items[#items + 1] = inv.activeitem
    end
    for slot = 1, (inv.maxslots or 0) do
        if inv.itemslots ~= nil and inv.itemslots[slot] ~= nil then
            items[#items + 1] = inv.itemslots[slot]
        end
    end
    if inv.equipslots ~= nil then
        for _, item in pairs(inv.equipslots) do
            items[#items + 1] = item
        end
    end
    for i = 1, #items do
        local item = items[i]
        if item ~= nil and item:IsValid() then
            if item.components ~= nil and item.components.container ~= nil then
                pcall(function() item.components.container:DestroyContents() end)
            end
            local ok, removed = pcall(function() return inv:RemoveItem(item, true) end)
            if ok and removed ~= nil and removed:IsValid() then
                pcall(function() removed:Remove() end)
            elseif item:IsValid() then
                pcall(function() item:Remove() end)
            end
        end
    end
end

local function reset_player_entity(player)
    if player == nil or not player:IsValid() then return end
    if player:HasTag("playerghost") then
        player:PushEvent("respawnfromghost")
    end
    local c = player.components
    if c == nil then return end
    if c.health ~= nil then
        c.health:SetInvincible(false)
        c.health:SetPercent(1)
    end
    if c.hunger ~= nil then
        c.hunger:Resume()
        c.hunger:SetPercent(1)
    end
    if c.sanity ~= nil then
        c.sanity:SetPercent(1)
    end
    if c.temperature ~= nil then
        c.temperature:SetTemperature(25)
    end
    if c.moisture ~= nil then
        c.moisture:SetPercent(0)
    end
    if c.burnable ~= nil and c.burnable:IsBurning() then
        c.burnable:Extinguish()
    end
    if c.freezable ~= nil and c.freezable:IsFrozen() then
        c.freezable:Unfreeze()
    end
    if c.cursable ~= nil and c.cursable.curses ~= nil and (c.cursable.curses.MONKEY or 0) > 0 then
        pcall(function()
            c.cursable:RemoveCurse("MONKEY", c.cursable.curses.MONKEY, false)
            c.cursable.curses.MONKEY = 0
        end)
    end
    empty_player_inventory(player)
    if c.builder ~= nil and c.builder.buffered_builds ~= nil then
        local names = {}
        for name in pairs(c.builder.buffered_builds) do
            names[#names + 1] = name
        end
        for i = 1, #names do
            pcall(function() c.builder:SetBuildBuffered(names[i], false) end)
        end
    end
    pcall(function() player:ClearBufferedAction() end)
    if c.locomotor ~= nil then
        c.locomotor:Stop()
    end
    if player.sg ~= nil and not player.sg:HasStateTag("idle") then
        pcall(function() player.sg:GoToState("idle") end)
    end
end

local function is_land_clear(map, x, z, clearance)
    clearance = clearance or 4
    if not map:IsPassableAtPoint(x, 0, z) or not map:IsAboveGroundAtPoint(x, 0, z) then
        return false
    end
    for dx = -clearance, clearance, 4 do
        for dz = -clearance, clearance, 4 do
            if not map:IsPassableAtPoint(x + dx, 0, z + dz)
                or not map:IsAboveGroundAtPoint(x + dx, 0, z + dz)
            then
                return false
            end
        end
    end
    return true
end

local function is_ocean_clear(map, x, z)
    if not map:IsOceanTileAtPoint(x, 0, z) then
        return false
    end
    -- Require >= 4u (and verify 6u ring) of open ocean around center for boats / bosses
    for _, r in ipairs({ 4, 6 }) do
        for step = 0, 7 do
            local a = step * (math.pi / 4)
            local px = x + r * math.cos(a)
            local pz = z + r * math.sin(a)
            if not map:IsOceanTileAtPoint(px, 0, pz) then
                return false
            end
        end
    end
    return true
end

local function find_arena_origin()
    if state.arena_x ~= nil and state.arena_z ~= nil then
        return state.arena_x, state.arena_z
    end
    local TheWorld = g("TheWorld")
    local map = TheWorld ~= nil and TheWorld.Map or nil

    -- 1. Prefer dst-debugger's canonical home arena (64x64 clear land near portal)
    local dbg = g("dbg")
    if dbg ~= nil and type(dbg.home) == "function" then
        local ok, hx, hz = pcall(dbg.home)
        if ok and type(hx) == "number" and type(hz) == "number" then
            state.arena_x, state.arena_z = hx, hz
            return hx, hz
        end
    end

    -- 2. Check live player's current position if it has clear land around it
    local live = get_live_player()
    if live ~= nil and map ~= nil then
        local lx, _, lz = live.Transform:GetWorldPosition()
        if is_land_clear(map, lx, lz, 12) then
            state.arena_x, state.arena_z = math.floor(lx), math.floor(lz)
            return state.arena_x, state.arena_z
        end
    end

    -- 3. Expanding ring search around portal / origin
    if map ~= nil then
        local cx, _, cz = 0, 0, 0
        local TheSim = g("TheSim")
        if TheSim ~= nil then
            local portal = TheSim:FindFirstEntityWithTag("multiplayer_portal")
                or TheSim:FindFirstEntityWithTag("migrator")
            if portal ~= nil and portal.Transform ~= nil then
                cx, _, cz = portal.Transform:GetWorldPosition()
            end
        end
        for radius = 0, 640, 8 do
            local steps = radius == 0 and 1 or 16
            for step = 0, steps - 1 do
                local a = step * (2 * math.pi / steps)
                local x = math.floor(cx + radius * math.cos(a))
                local z = math.floor(cz + radius * math.sin(a))
                if is_land_clear(map, x, z, 12) then
                    state.arena_x, state.arena_z = x, z
                    return x, z
                end
            end
        end
    end

    error("harness: could not locate passable arena origin", 0)
end

local function is_attached_to(ent, target)
    if ent == nil or target == nil then return false end
    local cur = ent
    for _ = 1, 8 do
        if cur == target then return true end
        local p = (cur.entity ~= nil and cur.entity.GetParent ~= nil) and cur.entity:GetParent() or nil
        if p == nil then return false end
        cur = p
    end
    return false
end

local function clear_area_at(x, z, r, live_player, preexisting)
    local TheSim = g("TheSim")
    local TheWorld = g("TheWorld")
    if TheSim == nil then return 0 end
    r = r or 32
    local removed = 0
    local ents = TheSim:FindEntities(x, 0, z, r, nil, CLEAR_EXCLUDE_TAGS)
    for i = 1, #ents do
        local ent = ents[i]
        if ent ~= nil
            and ent ~= live_player
            and ent ~= TheWorld
            and ent:IsValid()
            and ent.prefab ~= nil
            and not KEEP_PREFABS[ent.prefab]
            -- Burnable owns these effects, including followers with no
            -- parent. A pre-existing plant can still be burning after the
            -- scene ends. Removing its FX here breaks its later KillFX.
            and not (ent.components and ent.components.firefx)
            and ent.prefab ~= "firefx_light" -- removed with the owning FireFX
            and not is_attached_to(ent, live_player)
            and (preexisting == nil or not preexisting[ent])
        then
            pcall(function() ent:Remove() end)
            removed = removed + 1
        end
    end
    return removed
end

--------------------------------------------------------------------------
-- Real-world landmark, biome & ocean stage resolution
--------------------------------------------------------------------------
local function find_passable_near(map, cx, cz, min_r, max_r, clearance)
    if map == nil then return nil, nil end
    min_r = min_r or 0
    max_r = max_r or 44
    clearance = clearance or 4
    local clearances = clearance > 0 and { clearance, 2, 0 } or { 0 }
    for _, clr in ipairs(clearances) do
        for radius = min_r, max_r, 4 do
            local steps = radius == 0 and 1 or 16
            for step = 0, steps - 1 do
                local a = step * (2 * math.pi / steps)
                local x = math.floor(cx + radius * math.cos(a))
                local z = math.floor(cz + radius * math.sin(a))
                if clr == 0 then
                    if map:IsPassableAtPoint(x, 0, z) and map:IsAboveGroundAtPoint(x, 0, z) then
                        return x, z
                    end
                elseif is_land_clear(map, x, z, clr) then
                    return x, z
                end
            end
        end
    end
    return nil, nil
end

local function find_ocean_near(map, cx, cz, min_r, max_r)
    if map == nil then return nil, nil end
    min_r = min_r or 6
    max_r = max_r or 240
    for radius = min_r, max_r, 8 do
        local steps = radius == 0 and 1 or 24
        for step = 0, steps - 1 do
            local a = step * (2 * math.pi / steps)
            local x = math.floor(cx + radius * math.cos(a))
            local z = math.floor(cz + radius * math.sin(a))
            if is_ocean_clear(map, x, z) then
                return x, z
            end
        end
    end
    return nil, nil
end

local function find_landmark_entity(prefabs)
    if type(prefabs) ~= "table" or #prefabs == 0 then
        return nil
    end
    local Ents = g("Ents")
    if Ents == nil then return nil end
    local wanted = {}
    for i = 1, #prefabs do
        wanted[prefabs[i]] = i
    end
    local best_ent = nil
    local best_prio = 9999
    for _, ent in pairs(Ents) do
        if ent ~= nil and ent.prefab ~= nil and wanted[ent.prefab] ~= nil then
            local prio = wanted[ent.prefab]
            if prio < best_prio and ent:IsValid() and ent.Transform ~= nil and not ent:HasTag("INLIMBO") then
                best_ent = ent
                best_prio = prio
                if prio == 1 then
                    break
                end
            end
        end
    end
    return best_ent
end

local function find_topology_center(task_prefixes)
    if type(task_prefixes) ~= "table" or #task_prefixes == 0 then
        return nil, nil
    end
    local TheWorld = g("TheWorld")
    local topo = TheWorld ~= nil and TheWorld.topology or nil
    if topo == nil or topo.ids == nil or topo.nodes == nil then
        return nil, nil
    end
    local map = TheWorld.Map
    for _, prefix in ipairs(task_prefixes) do
        for i, id in ipairs(topo.ids) do
            local sid = tostring(id or "")
            if sid:sub(1, #prefix) == prefix or sid:find(prefix, 1, true) then
                local node = topo.nodes[i]
                if node ~= nil and node.cent ~= nil then
                    local nx, nz = node.cent[1], node.cent[2]
                    if type(nx) == "number" and type(nz) == "number" then
                        local sx, sz = find_passable_near(map, nx, nz, 0, 36, 4)
                        if sx ~= nil then
                            return sx, sz
                        end
                    end
                end
            end
        end
    end
    return nil, nil
end

local function resolve_location(loc)
    local TheWorld = g("TheWorld")
    local map = TheWorld ~= nil and TheWorld.Map or nil
    if type(loc) ~= "table" then
        local ax, az = find_arena_origin()
        return ax, az, "Home Arena", nil
    end
    local label = tostring(loc.label or "World Stage")
    local offset = tonumber(loc.offset) or 6
    local clearance = tonumber(loc.clearance) or 4

    -- 1. Prefer real world landmark entity (pigking, dragonfly_spawner, oasislake,
    --    beequeenhive, moon_altar_rock_*, hermithouse, crabking, monkeyqueen,
    --    ancient_altar, minotaur, atrium_gate, toadstool_cap, daywalker_pillar, archive_orchestrina_main).
    local landmark = find_landmark_entity(loc.prefabs)
    if landmark ~= nil and map ~= nil then
        local lx, _, lz = landmark.Transform:GetWorldPosition()
        if loc.ocean == true then
            local ox, oz = find_ocean_near(map, lx, lz, math.max(0, offset), 120)
            if ox ~= nil then
                return ox, oz, label, landmark
            end
        else
            local sx, sz = find_passable_near(map, lx, lz, offset, offset + 40, clearance)
            if sx ~= nil then
                return sx, sz, label, landmark
            end
        end
    end

    -- 2. Fallback to real biome node in TheWorld.topology (Badlands, Great Plains,
    --    Squeltch, MoonIsland_*, Sacred, TheLabyrinth, AtriumMaze, ArchiveMaze, etc.).
    local tx, tz = find_topology_center(loc.task_prefixes)
    if tx ~= nil then
        if loc.ocean == true and map ~= nil then
            local ox, oz = find_ocean_near(map, tx, tz, 8, 220)
            if ox ~= nil then
                return ox, oz, label, nil
            end
        end
        return tx, tz, label, nil
    end

    -- 3. Final fallback to default clear arena (works on any custom/minimal map).
    local ax, az = find_arena_origin()
    if loc.ocean == true and map ~= nil then
        local ox, oz = find_ocean_near(map, ax, az, 12, 900)
        if ox ~= nil then
            return ox, oz, label, nil
        end
    end
    return ax, az, label, nil
end

local function snapshot_preexisting(rec, x, z, r)
    local TheSim = g("TheSim")
    local TheWorld = g("TheWorld")
    if TheSim == nil or rec == nil then return end
    rec.preexisting = rec.preexisting or {}
    rec.visited_stages = rec.visited_stages or {}
    rec.visited_stages[#rec.visited_stages + 1] = { x = x, z = z }
    local ents = TheSim:FindEntities(x, 0, z, r or 56, nil, CLEAR_EXCLUDE_TAGS)
    for i = 1, #ents do
        local ent = ents[i]
        if ent ~= nil and ent ~= rec.live_player and ent ~= TheWorld and ent:IsValid() then
            -- Never treat our own already-tracked scene entities as preexisting.
            if not rec.tracked_set[ent] then
                rec.preexisting[ent] = true
            end
        end
    end
end

local function announce_stage(live, label, scene_name)
    local msg = label
    if scene_name ~= nil and scene_name ~= "" then
        msg = string.format("[%s] %s", tostring(label), tostring(scene_name))
    end
    if live ~= nil and live:IsValid() and live.components ~= nil and live.components.talker ~= nil then
        pcall(function() live.components.talker:Say(msg, 4.0) end)
    end
    local TheNet = g("TheNet")
    if TheNet ~= nil and type(TheNet.Announce) == "function" then
        pcall(function() TheNet:Announce(msg) end)
    end
end

local function ensure_cave_light(x, z)
    local TheWorld = g("TheWorld")
    local dbg = g("dbg")
    if TheWorld ~= nil and TheWorld:HasTag("cave") and dbg ~= nil and type(dbg.light) == "function" then
        pcall(dbg.light, x, z, 42)
    end
end

--------------------------------------------------------------------------
-- Scene loader (accepts array of scenes, single scene, .scenes, or fn)
--------------------------------------------------------------------------
local function stem_from_path(path)
    local base = tostring(path or "scene"):match("([^/\\]+)$") or "scene"
    return (base:gsub("%.lua$", ""))
end

local function normalize_loaded_module(mod, filename)
    local out = {}
    local stem = stem_from_path(filename)

    local function add_one(entry, sub_idx)
        if type(entry) == "function" then
            local id = sub_idx and (stem .. "_" .. tostring(sub_idx)) or stem
            out[#out + 1] = { id = id, name = id, file = filename, run = entry }
            return
        end
        if type(entry) ~= "table" then return end
        local run_fn = entry.run or entry.fn or entry.test or entry.func
        if type(run_fn) == "function" then
            local id = entry.id or (sub_idx and (stem .. "_" .. tostring(sub_idx)) or stem)
            local name = entry.name or entry.title or entry.desc or id
            out[#out + 1] = {
                id = tostring(id),
                name = tostring(name),
                file = filename,
                shard = tostring(entry.shard or "master"),
                location = entry.location,
                run = run_fn,
            }
        end
    end

    if type(mod) == "function" then
        add_one(mod, nil)
    elseif type(mod) == "table" then
        local direct_fn = mod.run or mod.fn or mod.test or mod.func
        if type(direct_fn) == "function" then
            add_one(mod, nil)
        elseif type(mod.scenes) == "table" then
            for i = 1, #mod.scenes do
                add_one(mod.scenes[i], i)
            end
        else
            for i = 1, #mod do
                add_one(mod[i], i)
            end
        end
    end

    return out
end

function M.reset()
    if state.running_task ~= nil then
        pcall(function() state.running_task:Cancel() end)
        state.running_task = nil
    end
    state.scenes = {}
    state.active = nil
    state.arena_x = nil
    state.arena_z = nil
    return true
end

function M.load_file(path)
    local ok, mod = pcall(dofile, path)
    if not ok then
        error("failed to load scene file '" .. tostring(path) .. "': " .. tostring(mod), 0)
    end
    local added = normalize_loaded_module(mod, path)
    for i = 1, #added do
        state.scenes[#state.scenes + 1] = added[i]
    end
    return #added
end

function M.load_source(filename, src)
    local chunk, err = loadstring(src, "@" .. tostring(filename))
    if chunk == nil then
        error("syntax error in scene '" .. tostring(filename) .. "': " .. tostring(err), 0)
    end
    local ok, mod = pcall(chunk)
    if not ok then
        error("runtime error loading scene '" .. tostring(filename) .. "': " .. tostring(mod), 0)
    end
    local added = normalize_loaded_module(mod, filename)
    for i = 1, #added do
        state.scenes[#state.scenes + 1] = added[i]
    end
    return #added
end

function M.list_scenes(filter)
    local out = {}
    local needle = (filter ~= nil and filter ~= "") and tostring(filter):lower() or nil
    for i = 1, #state.scenes do
        local s = state.scenes[i]
        if needle == nil
            or s.id:lower():find(needle, 1, true)
            or s.name:lower():find(needle, 1, true)
            or s.file:lower():find(needle, 1, true)
        then
            out[#out + 1] = {
                index = i,
                id = s.id,
                name = s.name,
                file = s.file,
                shard = s.shard or "master",
                location_label = (type(s.location) == "table" and s.location.label) or "Home Arena",
            }
        end
    end
    return out
end

--------------------------------------------------------------------------
-- Per-scene Context Builder
--------------------------------------------------------------------------
local function build_context(scene_rec)
    local ctx = {}
    local TheWorld = g("TheWorld")
    local SpawnPrefab = g("SpawnPrefab")
    local dbg = g("dbg")

    function ctx.arena_origin()
        if scene_rec.stage_x ~= nil and scene_rec.stage_z ~= nil then
            return scene_rec.stage_x, scene_rec.stage_z
        end
        return find_arena_origin()
    end

    function ctx.landmark()
        return scene_rec.landmark
    end

    function ctx.goto_location(loc)
        local sx, sz, lbl, lm = resolve_location(loc)
        scene_rec.stage_x = sx
        scene_rec.stage_z = sz
        scene_rec.vantage_x = nil
        scene_rec.vantage_z = nil
        scene_rec.location_label = lbl
        scene_rec.landmark = lm
        snapshot_preexisting(scene_rec, sx, sz, 56)

        local live = scene_rec.live_player
        if live == nil or not live:IsValid() then
            live = get_live_player()
            scene_rec.live_player = live
        end
        local map = TheWorld ~= nil and TheWorld.Map or nil
        if live ~= nil and live:IsValid() then
            if map ~= nil and map:IsPassableAtPoint(sx, 0, sz) and map:IsAboveGroundAtPoint(sx, 0, sz) then
                teleport_entity(live, sx, 0, sz)
            elseif loc ~= nil and loc.ocean == true then
                -- For ocean stops, spawn a temporary boat or move near shore while scene mounts boat.
                local lx, lz = find_passable_near(map, sx, sz, 4, 40, 0)
                if lx ~= nil then
                    teleport_entity(live, lx, 0, lz)
                    scene_rec.vantage_x = lx
                    scene_rec.vantage_z = lz
                end
            end
        end
        ensure_cave_light(sx, sz)
        announce_stage(live, lbl, nil)
        return sx, sz, lm
    end

    function ctx.move_player(x, z)
        local live = scene_rec.live_player
        if live == nil or not live:IsValid() then
            live = get_live_player()
            scene_rec.live_player = live
        end
        if live ~= nil and live:IsValid() then
            teleport_entity(live, x, 0, z)
        end
        return live
    end

    function ctx.find_land(min_r)
        local ax, az = ctx.arena_origin()
        local map = TheWorld.Map
        -- If our current stage is already on clear passable land (e.g. Lunar Island,
        -- Hermit Island, Moon Quay, Ancient Ruins), stay right there instead of
        -- jumping off small islands!
        if map ~= nil then
            local sx, sz = find_passable_near(map, ax, az, 0, 36, 4)
            if sx ~= nil then
                return sx, sz
            end
        end
        min_r = min_r or 20
        for radius = math.max(8, min_r), math.max(600, min_r + 600), 8 do
            local steps = 24
            for step = 0, steps - 1 do
                local a = step * (2 * math.pi / steps)
                local x = math.floor(ax + radius * math.cos(a))
                local z = math.floor(az + radius * math.sin(a))
                if is_land_clear(map, x, z, 4) then
                    return x, z
                end
            end
        end
        error("ctx.find_land: no passable land found at min_r=" .. tostring(min_r), 2)
    end

    function ctx.find_ocean(min_r)
        min_r = min_r or 12
        local ax, az = ctx.arena_origin()
        local map = TheWorld.Map
        local ox, oz = nil, nil
        -- Check current stage itself first (e.g. Crab King ocean arena!).
        if map ~= nil and is_ocean_clear(map, ax, az) then
            ox, oz = ax, az
        end
        if ox == nil then
            for radius = math.max(8, min_r), math.max(900, min_r + 900), 8 do
                local steps = 32
                for step = 0, steps - 1 do
                    local a = step * (2 * math.pi / steps)
                    local x = math.floor(ax + radius * math.cos(a))
                    local z = math.floor(az + radius * math.sin(a))
                    if is_ocean_clear(map, x, z) then
                        ox, oz = x, z
                        break
                    end
                end
                if ox ~= nil then break end
            end
        end
        if ox == nil then
            error("ctx.find_ocean: no open ocean found at min_r=" .. tostring(min_r), 2)
        end

        scene_rec.ocean_points[#scene_rec.ocean_points + 1] = { x = ox, z = oz }
        snapshot_preexisting(scene_rec, ox, oz, 48)

        -- Keep the live Win64 Client camera on the ocean action!
        -- Locate a nearby passable land vantage point (8..28u) and move the
        -- live player there so the client loads & renders the ocean entities
        -- without risking drowning the player before a boat spawns.
        local live = scene_rec.live_player
        if live ~= nil and live:IsValid() then
            local px, _, pz = live.Transform:GetWorldPosition()
            local dx, dz = px - ox, pz - oz
            if dx * dx + dz * dz > 28 * 28 then
                local moved = false
                for r = 8, 28, 4 do
                    for step = 0, 15 do
                        local a = step * (math.pi / 8)
                        local sx = math.floor(ox + r * math.cos(a))
                        local sz = math.floor(oz + r * math.sin(a))
                        if map:IsPassableAtPoint(sx, 0, sz) and map:IsAboveGroundAtPoint(sx, 0, sz) then
                            teleport_entity(live, sx, 0, sz)
                            scene_rec.vantage_x = sx
                            scene_rec.vantage_z = sz
                            moved = true
                            break
                        end
                    end
                    if moved then break end
                end
            end
        end

        return ox, oz
    end

    function ctx.track(inst)
        if inst == nil then return nil end
        if inst == scene_rec.live_player or inst == TheWorld then
            return inst
        end
        if not scene_rec.tracked_set[inst] then
            scene_rec.tracked_set[inst] = true
            scene_rec.tracked[#scene_rec.tracked + 1] = inst
            if dbg ~= nil and type(dbg.guard_spare) == "table" and inst.prefab ~= nil then
                if not dbg.guard_spare[inst.prefab] then
                    dbg.guard_spare[inst.prefab] = true
                    scene_rec.added_spares[#scene_rec.added_spares + 1] = inst.prefab
                end
            end
        end
        return inst
    end

    function ctx.spawn_at(prefab, x, y, z)
        if type(prefab) ~= "string" then
            error("ctx.spawn_at: prefab must be a string, got " .. type(prefab), 2)
        end
        local inst = SpawnPrefab(prefab)
        if inst == nil then
            error("ctx.spawn_at: SpawnPrefab returned nil for '" .. prefab .. "'", 2)
        end
        teleport_entity(inst, x or 0, y or 0, z or 0)
        if inst.entity ~= nil and inst.entity.SetCanSleep ~= nil then
            inst.entity:SetCanSleep(false)
        end
        scene_rec.spawned_count = scene_rec.spawned_count + 1
        return ctx.track(inst)
    end

    function ctx.spawn(prefab, dx, dz)
        local ax, az = ctx.arena_origin()
        return ctx.spawn_at(prefab, ax + (dx or 0), 0, az + (dz or 0))
    end

    function ctx.player(prefab)
        local ax, az = ctx.arena_origin()
        local live = scene_rec.live_player
        if live == nil or not live:IsValid() then
            live = get_live_player()
            scene_rec.live_player = live
        end

        -- Reuse the live connected player whenever no specific other character
        -- is requested (so the Win64 Client receives full player replication,
        -- inventory/HUD sync, NetVars, and camera tracking).
        -- If ctx.find_ocean() already positioned the live camera on a shore
        -- vantage point, keep them there instead of pulling back to arena origin.
        local target_x = scene_rec.vantage_x or ax
        local target_z = scene_rec.vantage_z or az
        if live ~= nil and live:IsValid() and (prefab == nil or prefab == live.prefab) then
            reset_player_entity(live)
            teleport_entity(live, target_x, 0, target_z)
            if live.entity ~= nil and live.entity.SetCanSleep ~= nil then
                live.entity:SetCanSleep(false)
            end
            if live.components ~= nil and live.components.health ~= nil then
                live.components.health:SetInvincible(true)
            end
            scene_rec.used_live_player = true
            return live
        end

        -- Otherwise spawn a temporary server-side character right in the
        -- arena beside the live connected player (visible on screen without
        -- disconnecting/rejoining the client).
        local char_prefab = prefab or "wilson"
        local p = SpawnPrefab(char_prefab)
        if p == nil then
            error("ctx.player: SpawnPrefab returned nil for '" .. tostring(char_prefab) .. "'", 2)
        end
        if p.userid == nil or p.userid == "" then
            p.userid = "SJ_TEST_" .. tostring(p.GUID)
        end
        teleport_entity(p, ax, 0, az)
        if p.entity ~= nil and p.entity.SetCanSleep ~= nil then
            p.entity:SetCanSleep(false)
        end
        if p.components ~= nil and p.components.health ~= nil then
            p.components.health:SetInvincible(true)
        end
        scene_rec.spawned_count = scene_rec.spawned_count + 1
        scene_rec.temp_players[#scene_rec.temp_players + 1] = p
        return ctx.track(p)
    end

    function ctx.give(p, prefab, count)
        if p == nil or not p:IsValid() or p.components == nil or p.components.inventory == nil then
            error("ctx.give: invalid player or missing inventory component", 2)
        end
        if type(prefab) ~= "string" then
            error("ctx.give: prefab must be a string", 2)
        end
        count = math.max(1, math.floor(count or 1))
        local first = SpawnPrefab(prefab)
        if first == nil then
            error("ctx.give: SpawnPrefab returned nil for '" .. prefab .. "'", 2)
        end

        if count > 1 and first.components ~= nil and first.components.stackable ~= nil then
            local maxsz = first.components.stackable.maxsize or count
            local give_n = math.min(count, maxsz)
            first.components.stackable:SetStackSize(give_n)
            ctx.track(first)
            p.components.inventory:GiveItem(first)
            local remaining = count - give_n
            while remaining > 0 do
                local extra = SpawnPrefab(prefab)
                if extra == nil then break end
                local n = math.min(remaining, extra.components.stackable and extra.components.stackable.maxsize or remaining)
                if extra.components.stackable ~= nil then
                    extra.components.stackable:SetStackSize(n)
                end
                ctx.track(extra)
                p.components.inventory:GiveItem(extra)
                remaining = remaining - n
            end
            return first
        end

        ctx.track(first)
        p.components.inventory:GiveItem(first)
        for _ = 2, count do
            local extra = SpawnPrefab(prefab)
            if extra == nil then break end
            ctx.track(extra)
            p.components.inventory:GiveItem(extra)
        end
        return first
    end

    function ctx.kill(target, attacker)
        if target == nil or not target:IsValid() then
            error("ctx.kill: target is nil or invalid", 2)
        end
        local h = target.components ~= nil and target.components.health or nil
        if h ~= nil then
            if not h:IsDead() then
                -- Bypass maxdamagetakenperhit caps and invincibility while
                -- going through genuine DoDelta so death/killed events,
                -- stategraph death, and lootdropper all fire authentically.
                h._ignore_maxdamagetakenperhit = true
                h:DoDelta(-math.max((h.currenthealth or 1) + 1, 1e9), nil, "sj_test_kill", true, attacker, true)
                h._ignore_maxdamagetakenperhit = nil
            end
        else
            target:Remove()
        end
    end

    function ctx.clear_area(x, z, r)
        local ax, az = ctx.arena_origin()
        return clear_area_at(x or ax, z or az, r or 32, scene_rec.live_player, scene_rec.preexisting)
    end

    function ctx.step(n)
        local ticks = math.max(1, math.floor(n or 1))
        coroutine.yield(ticks)
    end

    function ctx.wait_until(fn, max_ticks, desc)
        max_ticks = math.max(1, math.floor(max_ticks or 90))
        if fn() then return 0 end
        for i = 1, max_ticks do
            ctx.step(1)
            if fn() then
                return i
            end
        end
        error("wait_until timeout (" .. tostring(max_ticks) .. " ticks): " .. tostring(desc or ""), 2)
    end

    function ctx.assert(cond, msg)
        if not cond then
            error("assertion failed: " .. tostring(msg or "condition is false"), 2)
        end
        return cond
    end

    function ctx.assert_eq(a, b, msg)
        if a ~= b then
            local suffix = msg ~= nil and (" (" .. tostring(msg) .. ")") or ""
            error(string.format("assert_eq failed%s: %s ~= %s", suffix, tostring(a), tostring(b)), 2)
        end
        return a
    end

    function ctx.info(msg)
        local text = tostring(msg)
        print("[SCENE-INFO] " .. scene_rec.id .. ": " .. text)
        if #scene_rec.info_lines < 64 then
            scene_rec.info_lines[#scene_rec.info_lines + 1] = text
        end
    end

    return ctx
end

--------------------------------------------------------------------------
-- Scene cleanup (safe to call even after errors or interruption)
--------------------------------------------------------------------------
function M.cleanup_scene()
    if state.running_task ~= nil then
        pcall(function() state.running_task:Cancel() end)
        state.running_task = nil
    end

    local rec = state.active
    local dbg = g("dbg")
    local TheWorld = g("TheWorld")

    if rec ~= nil then
        rec.capturing = false

        -- 1. Reset & unequip live player first so equippable onunequip hooks
        --    properly restore Hide("HEAD")/Show("HEAD") and remove follow-FX
        --    (lunarplanthat_fx, voidclothhat_fx, thuriblebody) cleanly.
        local live = rec.live_player
        if live == nil or not live:IsValid() then
            live = get_live_player()
        end
        if live ~= nil and live:IsValid() then
            if dbg ~= nil and type(dbg.reset_player) == "function" then
                pcall(dbg.reset_player)
            else
                pcall(reset_player_entity, live)
            end
        end

        -- 2. Empty inventories of temporary spawned players so removing
        --    them does not scatter items onto the ground.
        for i = #rec.temp_players, 1, -1 do
            local tp = rec.temp_players[i]
            if tp ~= nil and tp:IsValid() then
                pcall(empty_player_inventory, tp)
            end
        end

        -- 3. Remove all tracked entities in reverse spawn order.
        for i = #rec.tracked, 1, -1 do
            local ent = rec.tracked[i]
            if ent ~= nil and ent ~= rec.live_player and ent ~= TheWorld and ent:IsValid() then
                pcall(function() ent:Remove() end)
            end
        end

        -- 4. Sweep all visited stages + ocean sites for leftover loot, ash,
        --    corpses, minions, or projectiles while preserving real world
        --    landmarks and natural biome scenery via `rec.preexisting`.
        local visited = rec.visited_stages or {}
        for i = 1, #visited do
            local pt = visited[i]
            clear_area_at(pt.x, pt.z, 46, live, rec.preexisting)
        end
        for i = 1, #rec.ocean_points do
            local pt = rec.ocean_points[i]
            clear_area_at(pt.x, pt.z, 46, live, rec.preexisting)
        end

        -- 5. Restore dbg.guard_spare & dbg.keep.
        if dbg ~= nil then
            if type(dbg.guard_spare) == "table" then
                for i = 1, #rec.added_spares do
                    dbg.guard_spare[rec.added_spares[i]] = nil
                end
            end
            if rec.prev_dbg_keep ~= nil then
                dbg.keep = rec.prev_dbg_keep
            end
        end

        state.active = nil
    else
        -- No active scene record: still ensure live player is cleanly reset.
        local live = get_live_player()
        if live ~= nil and live:IsValid() then
            if dbg ~= nil and type(dbg.reset_player) == "function" then
                pcall(dbg.reset_player)
            else
                pcall(reset_player_entity, live)
            end
        end
    end

    -- 6. Reset world season, precipitation, phase, and clock segments.
    if TheWorld ~= nil then
        if dbg ~= nil and type(dbg.mild_season) == "function" then
            pcall(dbg.mild_season)
        elseif TheWorld.state ~= nil then
            if TheWorld.state.israining or TheWorld.state.issnowing then
                TheWorld:PushEvent("ms_forceprecipitation", false)
            end
            if TheWorld.state.season ~= "autumn" then
                TheWorld:PushEvent("ms_setseason", "autumn")
            end
        end
        if TheWorld.state ~= nil and TheWorld.state.phase ~= "day" then
            TheWorld:PushEvent("ms_setphase", "day")
        end
        if dbg ~= nil and type(dbg.restore_clock) == "function" then
            pcall(dbg.restore_clock)
        end
    end

    collectgarbage("collect")
    return true
end

--------------------------------------------------------------------------
-- Single-scene coroutine driver (one real DST engine tick per step)
--------------------------------------------------------------------------
local function start_scene_async(scene, opts, on_done)
    opts = opts or {}
    local TheWorld = g("TheWorld")
    local TheSim = g("TheSim")
    local dbg = g("dbg")

    -- Clean up any leftover state from a previous scene first.
    if state.active ~= nil then
        M.cleanup_scene()
    end

    local ax, az, loc_label, landmark = resolve_location(scene.location)
    local live = get_live_player()
    local map = TheWorld ~= nil and TheWorld.Map or nil

    -- Pre-scene stage prep: reset live player and travel to this scene's real
    -- biome/landmark (leaving real world scenery intact!).
    local vantage_x, vantage_z = nil, nil
    if live ~= nil and live:IsValid() then
        if dbg ~= nil and type(dbg.reset_player) == "function" then
            pcall(dbg.reset_player)
        else
            pcall(reset_player_entity, live)
        end
        if map ~= nil and map:IsPassableAtPoint(ax, 0, az) and map:IsAboveGroundAtPoint(ax, 0, az) then
            teleport_entity(live, ax, 0, az)
        elseif type(scene.location) == "table" and scene.location.ocean == true then
            local lx, lz = find_passable_near(map, ax, az, 4, 48, 0)
            if lx ~= nil then
                teleport_entity(live, lx, 0, lz)
                vantage_x, vantage_z = lx, lz
            end
        else
            teleport_entity(live, ax, 0, az)
        end
    end
    ensure_cave_light(ax, az)
    announce_stage(live, loc_label, scene.name)

    local prev_keep = dbg ~= nil and dbg.keep or nil
    if dbg ~= nil then
        dbg.keep = false
    end

    local crashes_before = (dbg ~= nil and dbg.crashes) or 0
    local start_wall = os.time()
    local start_clock = (dbg ~= nil and type(dbg.clock) == "function") and dbg.clock() or nil
    local start_tick = (TheSim ~= nil and TheSim.GetTick ~= nil) and TheSim:GetTick() or 0

    local rec = {
        id = scene.id,
        name = scene.name,
        file = scene.file,
        shard = scene.shard or "master",
        stage_x = ax,
        stage_z = az,
        vantage_x = vantage_x,
        vantage_z = vantage_z,
        location_label = loc_label,
        landmark = landmark,
        live_player = live,
        tracked = {},
        tracked_set = {},
        preexisting = {},
        visited_stages = {},
        temp_players = {},
        ocean_points = {},
        added_spares = {},
        info_lines = {},
        error_lines = {},
        engine_errors = 0,
        spawned_count = 0,
        used_live_player = false,
        capturing = true,
        prev_dbg_keep = prev_keep,
    }
    snapshot_preexisting(rec, ax, az, 56)
    state.active = rec

    local ctx = build_context(rec)
    local co = coroutine.create(function()
        scene.run(ctx)
    end)

    local settle_ticks = math.max(0, math.floor(opts.settle_ticks or 4))
    local defer_cleanup = (opts.defer_cleanup == true)
    local wait_ticks = 0
    local scene_ticks = 0
    local settling = false
    local settle_left = 0
    local scene_ok = true
    local scene_err = nil

    local function finish_now()
        if state.running_task ~= nil then
            pcall(function() state.running_task:Cancel() end)
            state.running_task = nil
        end
        rec.capturing = false

        local crashes_after = (dbg ~= nil and dbg.crashes) or 0
        local crash_delta = math.max(0, crashes_after - crashes_before)
        local end_tick = (TheSim ~= nil and TheSim.GetTick ~= nil) and TheSim:GetTick() or start_tick
        local wall_s
        if start_clock ~= nil and dbg ~= nil and type(dbg.clock) == "function" then
            wall_s = math.max(0, (dbg.clock() - start_clock) / 1000.0)
        else
            wall_s = math.max(0, os.difftime(os.time(), start_wall))
        end

        local last_ocean = rec.ocean_points[#rec.ocean_points]
        local result = {
            id = scene.id,
            name = scene.name,
            file = scene.file,
            ok = scene_ok and (rec.engine_errors == 0) and (crash_delta == 0),
            lua_ok = scene_ok,
            err = scene_err,
            ticks = scene_ticks,
            sim_ticks = math.max(0, end_tick - start_tick),
            wall_s = wall_s,
            engine_errors = rec.engine_errors + crash_delta,
            crash_delta = crash_delta,
            error_lines = rec.error_lines,
            info_lines = rec.info_lines,
            spawned_count = rec.spawned_count,
            arena_x = rec.stage_x or ax,
            arena_z = rec.stage_z or az,
            location_label = rec.location_label or loc_label,
            shard = (TheWorld ~= nil and TheWorld:HasTag("cave")) and "caves" or "master",
            ocean_x = last_ocean and last_ocean.x or nil,
            ocean_z = last_ocean and last_ocean.z or nil,
        }

        if not defer_cleanup then
            M.cleanup_scene()
        end

        on_done(result)
    end

    state.running_task = TheWorld:DoPeriodicTask(0, function()
        if settling then
            if settle_left <= 0 then
                finish_now()
            else
                settle_left = settle_left - 1
            end
            return
        end

        scene_ticks = scene_ticks + 1
        if wait_ticks > 1 then
            wait_ticks = wait_ticks - 1
            return
        end
        wait_ticks = 0

        local ok, yielded = coroutine.resume(co)
        if not ok then
            scene_ok = false
            scene_err = tostring(yielded)
            finish_now()
            return
        end

        if coroutine.status(co) == "dead" then
            if settle_ticks > 0 and defer_cleanup then
                -- Leave entities live on screen for a few ticks so the Win64
                -- Client receives replication and renders the finished state.
                settling = true
                settle_left = settle_ticks
            else
                finish_now()
            end
            return
        end

        if type(yielded) == "number" and yielded > 0 then
            wait_ticks = math.floor(yielded)
        else
            wait_ticks = 1
        end
    end)
end

-- Run scene `idx` (1-based index in `state.scenes`).
-- Under dst-debugger, returns `dbg.defer(...)` so `d.server(...)` blocks
-- cleanly until the scene finishes while the game runs normally at full speed.
function M.run_scene(idx, opts)
    local scene = state.scenes[idx]
    if scene == nil then
        error("harness.run_scene: invalid scene index " .. tostring(idx), 0)
    end
    local dbg = g("dbg")
    if dbg ~= nil and type(dbg.defer) == "function" then
        return dbg.defer(function(resolve)
            start_scene_async(scene, opts, function(result)
                resolve(true, result)
            end)
        end)
    end
    error("harness.run_scene requires dst-debugger (dbg.defer not found)", 0)
end

--------------------------------------------------------------------------
-- Optional autorun driver (for standalone `_G._SJ_GAMEPLAY_CFG` invocation)
--------------------------------------------------------------------------
function M.run_all(cfg)
    cfg = cfg or {}
    M.reset()

    if type(cfg.scenes) == "table" then
        for i = 1, #cfg.scenes do
            M.load_file(cfg.scenes[i])
        end
    elseif type(cfg.scenes_dir) == "string" then
        -- Best-effort directory scan if io.popen is available.
        local io_lib = g("io")
        if io_lib ~= nil and type(io_lib.popen) == "function" then
            local p = io_lib.popen('ls -1 "' .. cfg.scenes_dir .. '"/*.lua 2>/dev/null | sort')
            if p ~= nil then
                for line in p:lines() do
                    if line ~= "" then
                        M.load_file(line)
                    end
                end
                p:close()
            end
        end
    end

    local queue = M.list_scenes(cfg.filter)
    local results = {}
    local passed, failed = 0, 0
    local pos = 1

    local function run_next()
        if pos > #queue then
            local summary = {
                passed = passed,
                failed = failed,
                total = #queue,
                results = results,
            }
            if type(cfg.out_json) == "string" and cfg.out_json ~= "" then
                local io_lib = g("io")
                if io_lib ~= nil and type(io_lib.open) == "function" then
                    local f = io_lib.open(cfg.out_json, "w")
                    if f ~= nil then
                        f:write(encode_json(summary))
                        f:close()
                    end
                end
            end
            print(string.format("GAMEPLAY_SUITE_DONE passed=%d failed=%d total=%d", passed, failed, #queue))
            if cfg.shutdown == true then
                local c_shutdown = g("c_shutdown")
                if type(c_shutdown) == "function" then
                    c_shutdown(false)
                end
            end
            return
        end

        local item = queue[pos]
        pos = pos + 1
        local scene = state.scenes[item.index]
        start_scene_async(scene, { defer_cleanup = false, settle_ticks = 0 }, function(res)
            results[#results + 1] = res
            if res.ok then
                passed = passed + 1
                print(string.format("[SJ-GAMEPLAY] PASS %s (%.2fs, %d ticks)", res.id, res.wall_s, res.ticks))
            else
                failed = failed + 1
                print(string.format("[SJ-GAMEPLAY] FAIL %s: %s (engine_errors=%d)",
                    res.id, tostring(res.err or "engine/crash error"), res.engine_errors))
            end
            run_next()
        end)
    end

    run_next()
    return true
end

rawset(_G, "_SJ_GAMEPLAY", M)

local auto_cfg = rawget(_G, "_SJ_GAMEPLAY_CFG")
if type(auto_cfg) == "table" and auto_cfg.autorun == true then
    M.run_all(auto_cfg)
end

return M
