-- StarveJIT Steam Workshop Companion Mod
-- Detects StarveJIT runtime status, compares the loaded engine with the companion,
-- applies optional client JIT mode toggle, and shows a clickable Main Menu status badge
-- with Workshop installation instructions and a fallback download link.

local G = GLOBAL
local rawget = G.rawget
local rawset = G.rawset
local pcall = G.pcall
local tostring = G.tostring
local type = G.type

local TARGET_DST_BUILD = "765779"
local COMPANION_VER = modinfo and modinfo.version or "?"
local RELEASES_URL = "https://github.com/f1sherb0y/StarveJIT/releases/latest"
local GITHUB_URL = "https://github.com/f1sherb0y/StarveJIT"

local SHOW_MENU_BADGE = GetModConfigData("show_menu_badge")
if SHOW_MENU_BADGE == nil then SHOW_MENU_BADGE = true end

local JIT_ENABLED = GetModConfigData("jit_enabled")
if JIT_ENABLED == nil then JIT_ENABLED = true end

local LOG_STATUS = GetModConfigData("log_status")
if LOG_STATUS == nil then LOG_STATUS = true end

-- Detect UI language safely (EN / ZH / ZHT / KO to match modinfo.lua)
local function GetLang()
    local loc = G.LOC and G.LOC.GetLocaleCode and G.LOC.GetLocaleCode() or ""
    if loc == "" then
        loc = G.LanguageTranslator and G.LanguageTranslator.defaultlang or ""
    end
    if loc == "zh" or loc == "zhr" then
        return 2
    elseif loc == "zht" then
        return 3
    elseif loc == "ko" then
        return 4
    end
    return 1
end

local function L(en, zh, zht, ko)
    local lang = GetLang()
    if lang == 2 then return zh end
    if lang == 3 then return zht or zh end
    if lang == 4 then return ko or en end
    return en
end

local function GetStarveJIT()
    local sj = rawget(G, "starvejit")
    if type(sj) == "table" and sj.version ~= nil then
        return sj
    end
    return nil
end

local function ParseSemver(ver_str)
    if type(ver_str) ~= "string" then return nil end
    return ver_str:match("(%d+%.%d+%.%d+)")
end

-- Steam and the native installer update independently. Never offer a downgrade.
local function IsOlder(installed, target)
    if not installed or not target then return false end
    local a, b = installed:gmatch("%d+"), target:gmatch("%d+")
    for i = 1, 3 do
        local x, y = G.tonumber(a()), G.tonumber(b())
        if x ~= y then return x < y end
    end
    return false
end

local function GetStatusSummary()
    local sj = GetStarveJIT()
    local app_build = rawget(G, "APP_VERSION") and tostring(rawget(G, "APP_VERSION")) or "unknown"
    if not sj then
        return {
            active = false,
            version = nil,
            semver = nil,
            update_needed = false,
            conflict_dlls = nil,
            os = nil,
            arch = nil,
            jit_on = false,
            app_build = app_build,
            build_match = (app_build == TARGET_DST_BUILD),
        }
    end
    local ok, jit_on = pcall(sj.status)
    local ver_str = tostring(sj.version or "StarveJIT")
    local semver = ParseSemver(ver_str)
    local update_needed = IsOlder(semver, ParseSemver(COMPANION_VER))
    local conflict_dlls = type(sj.conflict_dlls) == "string" and sj.conflict_dlls ~= "" and sj.conflict_dlls or nil
    return {
        active = true,
        version = ver_str,
        semver = semver,
        update_needed = update_needed,
        conflict_dlls = conflict_dlls,
        os = tostring(sj.os or "?"),
        arch = tostring(sj.arch or "?"),
        jit_on = ok and (jit_on == true) or false,
        app_build = app_build,
        build_match = true,
    }
end

-- Apply configured JIT mode when StarveJIT is active.
-- StarveJIT initializes JIT ON unless disabled via STARVEJIT_DST_JIT=0;
-- only call sj.off() when "Interpreter Only" is selected so env overrides
-- are never clobbered back on.
do
    local sj = GetStarveJIT()
    if sj and (not JIT_ENABLED) and type(sj.off) == "function" then
        pcall(sj.off)
    end

    if LOG_STATUS then
        local st = GetStatusSummary()
        if st.active then
            print(string.format(
                "[StarveJIT] Active: %s (%s/%s, JIT=%s, DST build=%s, companion=%s)%s",
                st.version, st.os, st.arch, st.jit_on and "ON" or "OFF", st.app_build, COMPANION_VER,
                st.update_needed and (" [Update available: v" .. COMPANION_VER .. "]") or ""
            ))
            if st.conflict_dlls then
                print("[StarveJIT] WARNING: Conflicting proxy DLL(s) detected in bin64: " .. st.conflict_dlls)
            end
        else
            print(string.format(
                "[StarveJIT] Not active (DST build=%s, target=%s). Download installer: %s",
                st.app_build, TARGET_DST_BUILD, RELEASES_URL
            ))
        end
    end
end

-- Expose a strict.lua-safe console helper: StarveJITStatus()
rawset(G, "StarveJITStatus", function()
    local st = GetStatusSummary()
    if st.active then
        local msg = string.format(
            "[StarveJIT] %s (%s/%s) | JIT: %s | DST Build: %s | Companion: %s",
            st.version, st.os, st.arch, st.jit_on and "ON" or "OFF", st.app_build, COMPANION_VER
        )
        print(msg)
        return msg
    else
        local msg = string.format(
            "[StarveJIT] Not installed / bypassed | DST Build: %s (target: %s)",
            st.app_build, TARGET_DST_BUILD
        )
        print(msg)
        return msg
    end
end)

-- Only the automatic prompt is dismissed. The version text stays clickable.
local HIDE_PROMPT_KEY = "starvejit_hide_install_prompt"
local promptHandled = false

local function AddStatusText(screen, st)
    local TextButton = G.require("widgets/textbutton")
    local build = screen.build_number
    local label
    if st.active then
        label = st.version
        if st.conflict_dlls then
            label = label .. L(" (DLL Conflict!)", "（DLL 冲突！）", "（DLL 衝突！）", " (DLL 충돌!)")
        elseif st.update_needed then
            label = label .. L(" (Update)", "（可更新）", "（可更新）", " (업데이트)")
        elseif not st.jit_on then
            label = label .. " (JIT OFF)"
        end
    elseif st.build_match then
        label = L("Install StarveJIT", "安装 StarveJIT", "安裝 StarveJIT", "StarveJIT 설치")
    else
        label = L("StarveJIT (Patch pending)", "StarveJIT（等待适配）",
            "StarveJIT（等待適配）", "StarveJIT (패치 대기 중)")
    end

    -- Reuse the game's localized two-line build string and its right edge.
    -- TextButton provides a transparent click target with no extra artwork.
    local btn = screen.fixed_root:AddChild(TextButton("StarveJITStatus"))
    btn:SetFont(build and build.font or G.BODYTEXTFONT)
    btn:SetTextSize(18)
    btn:SetTextColour(build and build:GetColour() or G.UICOLOURS.GOLD_UNIMPORTANT)
    btn:SetTextFocusColour(G.UICOLOURS.GOLD_SELECTED)
    btn:SetText(build and (build:GetString() .. "  ·  " .. label) or label)
    btn.text:SetHAlign(G.ANCHOR_RIGHT)
    if build then
        local x, y = build:GetPositionXYZ()
        local w, h = build:GetRegionSize()
        local width = G.math.max(w, (btn.text:GetRegionSize()))
        btn.text:SetRegionSize(width, h)
        btn.image:SetSize(width, h)
        btn:SetPosition(x + (w - width) / 2, y, 0)
        build:Hide()
    else
        btn:SetPosition(G.RESOLUTION_X / 2 - 25 - btn.text:GetRegionSize() / 2,
            -G.RESOLUTION_Y / 2 + 20, 0)
    end
    return btn
end

-- Wait for the main menu to be on top. Never cover a game dialog or interrupt
-- a player who has already moved to another screen during the preference read.
local function OfferInstall(screen, show)
    local previous = screen.OnBecomeActive
    screen.OnBecomeActive = function(self, ...)
        previous(self, ...)
        if promptHandled then return end
        self.inst:DoTaskInTime(0.5, function()
            if promptHandled or G.TheFrontEnd:GetActiveScreen() ~= self then return end
            G.TheSim:GetPersistentString(HIDE_PROMPT_KEY, function(ok, value)
                if ok and value == "1" then promptHandled = true end
                if promptHandled or G.TheFrontEnd:GetActiveScreen() ~= self then return end
                show(true)
            end)
        end)
    end
end

if SHOW_MENU_BADGE then
    AddClassPostConstruct("screens/redux/multiplayermainscreen", function(self)
        if not self or not self.fixed_root then
            return
        end

        local ok_pd, PopupDialogScreen = pcall(G.require, "screens/redux/popupdialog")
        local st = GetStatusSummary()
        local btn = AddStatusText(self, st)

        local function ShowDialog(automatic)
            if not ok_pd or not PopupDialogScreen or not G.TheFrontEnd then
                print("[StarveJIT] Menu unavailable. " .. RELEASES_URL)
                return
            end

            promptHandled = true
            local cur = GetStatusSummary()
            local title
            local body
            local primary_text
            local primary_url

            if cur.active and cur.conflict_dlls then
                title = L(
                    "StarveJIT — Conflicting DLL in bin64",
                    "StarveJIT — 检测到 bin64 冲突注入 DLL",
                    "StarveJIT — 偵測到 bin64 衝突注入 DLL",
                    "StarveJIT — bin64 충돌 DLL 감지"
                )
                body = string.format(L(
                    "Detected conflicting third-party proxy DLL(s) in <DST>/bin64/:\n%s\n\n"
                    .. "Old 240FPS / HyperSmooth (dinput8.dll) or residual LuaJIT2 (winmm.dll / Injector.dll) hooks stock Lua 5.1 internals and causes crashes.\n"
                    .. "StarveJIT bypassed colliding C++ hooks, but you MUST quit DST and remove the above DLL(s) from bin64/ for stability.\n"
                    .. "(Tip: Workshop 'DST Animation Tween' 3844633071 is supported.)",
                    "在游戏目录 bin64 下检测到冲突的第三方注入文件：\n%s\n\n"
                    .. "旧版 240 补帧 / HyperSmooth（dinput8.dll）或残留的 LuaJIT2（winmm.dll / Injector.dll）会强行读写原版 Lua 5.1 内存结构导致游戏闪退。\n"
                    .. "StarveJIT 已自动避让底层 C++ 钩子，但请先退出游戏并移走 bin64 下的上述文件以彻底消除闪退！\n"
                    .. "（提示：如需动画补帧，可搭配创意工坊《DST动画补帧》3844633071 使用。）",
                    "在遊戲目錄 bin64 下偵測到衝突的第三方注入檔案：\n%s\n\n"
                    .. "舊版 240 補幀 / HyperSmooth（dinput8.dll）或殘留的 LuaJIT2（winmm.dll / Injector.dll）會讀寫原版 Lua 5.1 記憶體結構導致閃退。\n"
                    .. "請先退出遊戲並移除 bin64 下的上述檔案以徹底消除閃退！（如需補幀可搭配工作坊《DST動畫補幀》3844633071。）",
                    "게임 폴더 bin64에서 충돌하는 프록시 DLL이 감지되었습니다:\n%s\n\n"
                    .. "구버전 240FPS / HyperSmooth (dinput8.dll) 또는 잔여 LuaJIT2 (winmm.dll / Injector.dll) 파일은 크래시를 유발합니다.\n"
                    .. "게임을 종료하고 bin64에서 위 파일을 제거한 뒤 다시 실행해 주세요."
                ), cur.conflict_dlls)
                primary_text = L("GitHub FAQ", "查看说明", "查看說明", "안내 보기")
                primary_url = GITHUB_URL
            elseif cur.active and not cur.update_needed then
                title = cur.version
                body = string.format(L(
                    "Engine active (%s / %s)\nClient JIT: %s   ·   DST build: %s\nWorkshop companion: v%s\n\nTo uninstall on Windows, run uninstall_windows.bat.",
                    "引擎已生效（%s / %s）\n客户端 JIT：%s   ·   游戏版本：%s\n创意工坊伴生模组：v%s\n\nWindows 卸载请运行 uninstall_windows.bat。",
                    "引擎已生效（%s / %s）\n用戶端 JIT：%s   ·   遊戲版本：%s\n工作坊伴生模組：v%s\n\nWindows 移除請執行 uninstall_windows.bat。",
                    "엔진 활성화 (%s / %s)\n클라이언트 JIT: %s   ·   DST 빌드: %s\n창작마당 보조 모드: v%s\n\nWindows 제거: uninstall_windows.bat 실행"
                ), cur.os, cur.arch, cur.jit_on and "ON" or "OFF", cur.app_build, COMPANION_VER)
                primary_text = L("GitHub Page", "访问 GitHub", "前往 GitHub", "GitHub 페이지")
                primary_url = GITHUB_URL
            elseif not cur.build_match then
                title = L(
                    "StarveJIT — Waiting for Build Update",
                    "StarveJIT — 等待适配新版本",
                    "StarveJIT — 等待適配新版本",
                    "StarveJIT — 빌드 업데이트 대기 중"
                )
                body = L(
                    string.format(
                        "Your DST client is Build %s, while this StarveJIT release targets Build %s.\n\n"
                        .. "For safety, StarveJIT automatically bypassed injection and fell back to stock Lua 5.1.\n"
                        .. "Check the Releases page for an update matching Build %s.",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    ),
                    string.format(
                        "当前游戏版本为 Build %s，本版 StarveJIT 适配目标为 Build %s。\n\n"
                        .. "为确保稳定，StarveJIT 已自动安全跳过注入并回落至原版引擎。\n"
                        .. "请点击下方按钮查看是否已发布适配 Build %s 的新版安装包。",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    ),
                    string.format(
                        "目前遊戲版本為 Build %s，本版 StarveJIT 適配目標為 Build %s。\n\n"
                        .. "為確保穩定，StarveJIT 已自動安全跳過注入並回退至原版引擎。\n"
                        .. "請點擊下方按鈕查看是否已發布適配 Build %s 的新版安裝包。",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    ),
                    string.format(
                        "현재 DST 빌드는 %s이며, 이 StarveJIT 릴리스는 빌드 %s용입니다.\n\n"
                        .. "안전을 위해 StarveJIT가 자동으로 비활성화되고 기본 Lua 5.1로 실행되었습니다.\n"
                        .. "빌드 %s 대응 업데이트가 릴리스되었는지 확인해 주세요.",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    )
                )
                primary_text = L("Check Releases", "查看新版发布", "查看新版發布", "릴리스 확인")
                primary_url = RELEASES_URL
            else
                if cur.update_needed then
                    title = L("StarveJIT Update", "StarveJIT 可更新", "StarveJIT 可更新", "StarveJIT 업데이트")
                    body = string.format(L(
                        "Engine: %s   ·   Workshop: v%s",
                        "当前引擎：%s   ·   伴生模组：v%s",
                        "目前引擎：%s   ·   伴生模組：v%s",
                        "엔진: %s   ·   보조 모드: v%s"
                    ), cur.version, COMPANION_VER)
                else
                    title = L("StarveJIT Setup", "StarveJIT 安装指引", "StarveJIT 安裝指引", "StarveJIT 설치 안내")
                    body = L(
                        "The Workshop mod is enabled. The engine is not running.",
                        "伴生模组已启用，尚未检测到 StarveJIT 引擎。",
                        "伴生模組已啟用，尚未偵測到 StarveJIT 引擎。",
                        "보조 모드는 켜져 있지만 StarveJIT 엔진이 실행되지 않았습니다."
                    )
                end
                body = body .. "\n\n" .. L(
                    "Quit DST and open your Steam library folder.\nsteamapps/workshop/content/322330/3853257361\nRun install_windows.bat (Proton: ./install_proton.sh).\nRestart DST. If files are missing, use the ZIP below.",
                    "退出游戏，在 Steam 库目录打开以下文件夹\nsteamapps/workshop/content/322330/3853257361\n运行 install_windows.bat（Proton 用 ./install_proton.sh）\n再启动游戏。缺少文件时可从下方下载压缩包。",
                    "退出遊戲，在 Steam 收藏庫目錄開啟以下資料夾\nsteamapps/workshop/content/322330/3853257361\n執行 install_windows.bat（Proton 用 ./install_proton.sh）\n再啟動遊戲。缺少檔案時可從下方下載壓縮檔。",
                    "게임을 종료하고 Steam 라이브러리 폴더를 여세요.\nsteamapps/workshop/content/322330/3853257361\ninstall_windows.bat (Proton: ./install_proton.sh) 실행 후\n게임을 다시 시작하세요. 파일이 없으면 ZIP을 받으세요."
                )
                primary_text = L("Download ZIP", "备用下载", "備用下載", "ZIP 다운로드")
                primary_url = RELEASES_URL
            end

            local popup
            local buttons = {
                {
                    text = primary_text,
                    cb = function()
                        -- Steam may silently ignore the request if the overlay is off.
                        local ok, result = pcall(rawget(G, "VisitURL"), primary_url)
                        local hint = ok and result ~= false
                            and L("If nothing opened, visit", "若未跳转，请用浏览器打开", "若未跳轉，請用瀏覽器開啟", "열리지 않으면 브라우저에서 여세요")
                            or L("Open in your browser", "请用浏览器打开", "請用瀏覽器開啟", "브라우저에서 여세요")
                        popup.dialog.body:SetString(body .. "\n" .. hint .. "\n" .. primary_url)
                    end,
                },
            }
            if automatic then
                buttons[#buttons + 1] = {
                    text = L("Don't show again", "不再显示", "不再顯示", "다시 보지 않기"),
                    cb = function()
                        G.TheSim:SetPersistentString(HIDE_PROMPT_KEY, "1", false)
                        G.TheFrontEnd:PopScreen()
                    end,
                }
            end
            buttons[#buttons + 1] = {
                text = L("Close", "关闭", "關閉", "닫기"),
                cb = function() G.TheFrontEnd:PopScreen() end,
            }

            popup = PopupDialogScreen(title, body, buttons, automatic and 235 or nil, "bigger", "dark_wide")
            G.TheFrontEnd:PushScreen(popup)
        end

        btn:SetOnClick(function() ShowDialog(false) end)
        if st.conflict_dlls and not promptHandled then
            local previous = self.OnBecomeActive
            self.OnBecomeActive = function(scr, ...)
                previous(scr, ...)
                if promptHandled then return end
                scr.inst:DoTaskInTime(0.5, function()
                    if promptHandled or G.TheFrontEnd:GetActiveScreen() ~= scr then return end
                    ShowDialog(false)
                end)
            end
        elseif not st.active and st.build_match and not promptHandled then
            OfferInstall(self, ShowDialog)
        end
        self.starvejit_badge = btn
    end)
end
