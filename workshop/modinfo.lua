-- StarveJIT Steam Workshop Companion Mod
-- modinfo.lua runs in a restricted sandbox (only `locale` is available).
-- Locale codes: zh / zhr = Simplified Chinese, zht = Traditional Chinese, ko = Korean.
local LANG = (locale == "zh" or locale == "zhr") and 2
    or locale == "zht" and 3
    or locale == "ko" and 4
    or 1

local function T(en, zh, zht, ko)
    if LANG == 2 then return zh end
    if LANG == 3 then return zht end
    if LANG == 4 then return ko end
    return en
end

name = "StarveJIT"
author = "f1sherb0y"
version = "1.1.2"
forumthread = ""
api_version = 10

dst_compatible = true
dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false

-- Client-only companion mod: loads on the Main Menu and in any world/server
-- (including self-hosted worlds) without forcing teammates or servers to subscribe.
client_only_mod = true
all_clients_require_mod = false

icon_atlas = "modicon.xml"
icon = "modicon.tex"

description = T([[
StarveJIT v1.1.2 — Performance engine for Don't Starve Together (Build 765779, 64-bit).

Crash reporting is on by default. Sentry receives unfiltered logs, Lua locals, mods, hardware, telemetry and Windows/Proton minidumps or Linux stacks on faults. These may include chat, personal data and memory fragments. Set STARVEJIT_REPORTS=0 to disable. On Proton use STARVEJIT_REPORTS=0 %command% in Steam Launch Options.

- Reduces late-game and heavy-modpack stutters and frame drops
- Compatible with encrypted/obfuscated mods and large content mods; full save parity with Vanilla
- Single install accelerates both the Client and Self-Hosted worlds (Master + Caves); safely falls back to Vanilla after game updates

Setup:
1. Enable this mod in Client Mods and click the "StarveJIT" text at the bottom-right of the Main Menu -> "Open Downloads"
2. Download StarveJIT-*-win64-dst.zip, extract it, and run install_windows.bat (Linux / Steam Deck: ./install_proton.sh; or copy dbghelp.dll and the StarveJIT/ folder into <DST>/bin64/)
3. Restart 64-bit Don't Starve Together

Source: https://github.com/f1sherb0y/StarveJIT
]], [[
StarveJIT v1.1.2 —— 《饥荒联机版》（Build 765779，64位）性能优化引擎。

故障上报默认开启。游戏或专服发生故障时，向 Sentry 发送未经隐私过滤的日志、Lua 局部变量、模组、硬件、运行数据，以及 Windows / Proton 小型转储或 Linux 调用栈。可能包含聊天、个人信息和内存片段。关闭可设置 STARVEJIT_REPORTS=0，Proton 启动选项使用 STARVEJIT_REPORTS=0 %command%。

- 显著降低大后期与多模组场景下的卡顿与掉帧
- 兼容加密与混淆模组及大型内容模组，世界生成与存档和原版一致
- 单次安装同时作用于客户端与自建房（地上 + 洞穴），游戏更新后自动回退原版

安装步骤：
1. 在客户端模组中启用本模组，点击主菜单右下角「StarveJIT」文字 →「打开下载页」
2. 下载 StarveJIT-*-win64-dst.zip，解压后运行 install_windows.bat（Linux / Steam Deck 运行 ./install_proton.sh；或手动将 dbghelp.dll 和 StarveJIT/ 文件夹复制到游戏 bin64/ 目录）
3. 重启 64 位游戏即可生效

开源地址：https://github.com/f1sherb0y/StarveJIT
]], [[
StarveJIT v1.1.2 —— 《饑荒聯機版》（Build 765779，64位元）效能最佳化引擎。

故障上報預設開啟。故障時向 Sentry 傳送未過濾的日誌、Lua 區域變數、模組、硬體、執行資料，以及 Windows / Proton 小型傾印或 Linux 呼叫堆疊，可能包含個人資訊。設定 STARVEJIT_REPORTS=0 關閉。Proton 啟動選項設為 STARVEJIT_REPORTS=0 %command%。

- 顯著降低大後期與多模組場景下的卡頓與掉幀
- 相容加密與混淆模組及大型內容模組，世界生成與存檔和原版一致
- 單次安裝同時作用於用戶端與自建房（地上 + 洞穴），遊戲更新後自動回退原版

安裝步驟：
1. 於用戶端模組中啟用本模組，點擊主選單右下角「StarveJIT」文字 →「開啟下載頁」
2. 下載 StarveJIT-*-win64-dst.zip，解壓縮後執行 install_windows.bat（Linux / Steam Deck 執行 ./install_proton.sh；或手動將 dbghelp.dll 和 StarveJIT/ 資料夾複製到遊戲 bin64/ 目錄）
3. 重啟 64 位元遊戲即可生效

開源位址：https://github.com/f1sherb0y/StarveJIT
]], [[
StarveJIT v1.1.2 — Don't Starve Together (Build 765779, 64-bit) 성능 최적화 엔진.

오류 보고는 기본적으로 활성화됩니다. 오류 발생 시 필터링하지 않은 로그, Lua 지역 변수, 모드, 하드웨어, 실행 정보 및 Windows / Proton 미니덤프 또는 Linux 호출 스택을 Sentry에 보냅니다. 개인정보가 포함될 수 있습니다. 끄려면 STARVEJIT_REPORTS=0을 설정하세요. Proton 시작 옵션은 STARVEJIT_REPORTS=0 %command%입니다.

- 후반부 및 대형 모드팩 환경의 끊김과 프레임 저하를 줄여 줍니다
- 암호화/난독화 모드 및 대형 콘텐츠 모드와 호환되며 원판과 동일한 세이브 형식을 유지합니다
- 한 번의 설치로 클라이언트와 로컬 호스트(지상 + 동굴)에 모두 적용되며, 게임 업데이트 시 자동으로 원판으로 복귀합니다

설치 방법:
1. 클라이언트 모드에서 활성화 후 메인 메뉴 오른쪽 아래 "StarveJIT" 문구 클릭 → "다운로드 페이지"
2. StarveJIT-*-win64-dst.zip을 받아 압축 해제 후 install_windows.bat 실행 (Linux / Steam Deck: ./install_proton.sh, 또는 dbghelp.dll과 StarveJIT/ 폴더를 게임 bin64/ 폴더에 직접 복사)
3. 64비트 DST 재시작

소스 코드: https://github.com/f1sherb0y/StarveJIT
]])

configuration_options = {
    {
        name = "show_menu_badge",
        label = T("Main Menu Status Text", "主菜单状态文字", "主選單狀態文字", "메인 메뉴 상태 표시"),
        hover = T(
            "Display StarveJIT active/setup status next to the build number on the main menu",
            "在主菜单右下角版本号旁显示 StarveJIT 运行状态，点击可查看安装指引",
            "在主選單右下角版本號旁顯示 StarveJIT 執行狀態，點擊可查看安裝指引",
            "메인 메뉴 오른쪽 아래 빌드 번호 옆에 StarveJIT 상태를 표시합니다"
        ),
        options = {
            { description = T("Enabled", "开启", "開啟", "사용"), data = true },
            { description = T("Disabled", "关闭", "關閉", "사용 안 함"), data = false },
        },
        default = true,
    },
    {
        name = "jit_enabled",
        label = T("Client JIT Mode", "客户端 JIT 开关", "用戶端 JIT 開關", "클라이언트 JIT 모드"),
        hover = T(
            "Affects the client process only. To disable JIT for both client and hosted caves/server, set env STARVEJIT_DST_JIT=0",
            "仅作用于客户端进程；若需同时关闭自建房洞穴/专用服的 JIT，请设置环境变量 STARVEJIT_DST_JIT=0",
            "僅作用於用戶端程序；若需同時關閉自建房洞穴/專用服的 JIT，請設定環境變數 STARVEJIT_DST_JIT=0",
            "클라이언트 프로세스에만 적용됩니다. 호스트 동굴/서버까지 끄려면 STARVEJIT_DST_JIT=0을 설정하세요"
        ),
        options = {
            { description = T("JIT On (Recommended)", "开启 JIT（推荐）", "開啟 JIT（推薦）", "JIT 켜기 (권장)"), data = true },
            { description = T("Interpreter Only", "仅汇编解释器", "僅組譯直譯器", "인터프리터 전용"), data = false },
        },
        default = true,
    },
    {
        name = "log_status",
        label = T("Startup Log Status", "启动日志状态输出", "啟動日誌狀態輸出", "시작 로그 상태 출력"),
        hover = T(
            "Print StarveJIT engine version and JIT status to client_log.txt on startup",
            "启动时在 client_log.txt 中打印 StarveJIT 引擎版本与 JIT 状态",
            "啟動時在 client_log.txt 中印出 StarveJIT 引擎版本與 JIT 狀態",
            "시작 시 client_log.txt에 StarveJIT 버전 및 JIT 상태를 기록합니다"
        ),
        options = {
            { description = T("Enabled", "开启", "開啟", "사용"), data = true },
            { description = T("Disabled", "关闭", "關閉", "사용 안 함"), data = false },
        },
        default = true,
    },
}
