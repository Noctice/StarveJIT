"""Integration tests for SJ_REPORTER_TESTS builds. All faults use disposable processes.
On Linux set SJ_REPORTER_TEST_BIN to the CMake output and SJ_REPORTER_WINE=1
for the cross-compiled suite. On Windows the default is RelWithDebInfo.
"""
from concurrent.futures import ThreadPoolExecutor
import http.server
import json
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import threading
import time
import unittest
import shutil

ROOT = Path(__file__).resolve().parents[2]
WINE = os.environ.get("SJ_REPORTER_WINE") == "1"
WINDOWS = WINE or os.name == "nt"
BASE = ROOT / "build/reporter-tests"
BIN = Path(os.environ.get("SJ_REPORTER_TEST_BIN", BASE / "RelWithDebInfo" if os.name == "nt" else BASE)).resolve()
MONITOR = BIN / ("StarveJITReporter.exe" if WINDOWS else "starvejit-reporter")
FIXTURE = BIN / ("SJReportFixture.exe" if WINDOWS else "sj_report_fixture")
PREFIX = [os.environ.get("STARVEJIT_WINE", "wine")] if WINE else []
ROLE = "client" if WINDOWS else "server"

START = """[00:00:00]: Version: 765779
[00:00:00]: Steam AppBuildID: 27075228
[00:00:00]: Loading mod: workshop-2130351510 (Auto Refuel) Version:25-6-24
[00:00:00]: Loading mod: InventoryLocal (本地模组) Version:dev-测试
[00:00:00]: Loading mod: workshop-3853257361 (StarveJIT) Version:1.1.3
[00:00:01]: Loading mod: workshop-1234567890 (Name @ α) Version:1.2.3
[00:00:01]: [StarveJIT] Active: StarveJIT 1.1.3 (Windows/x64, JIT=ON, DST build=765779, companion=1.1.3)
[00:00:01]: Threaded Renderer: ENABLED
[00:00:01]: GL_RENDERER: Test GPU 123
[00:00:01]: ordinary unclassified diagnostic
[00:00:02]: Reset() returning
"""
MSG = 'bad "value" on entity 100042 at 0xdeadbeef for 花朵'
LUA = f"""[00:00:04]: [string "../mods/workshop-1234567890/modmain.lua"]:42: {MSG}
LUA ERROR stack traceback:
../mods/workshop-1234567890/modmain.lua:42 in (local) DoRefuel (Lua) <38-55>
    inst = 100042 - wilson (valid:true)
    x = 42
=[C]:-1 in (method) GetPosition (C) <-1--1>
=(tail call):-1 in () (tail call) <-1--1>
scripts/update.lua:123 in () ? (Lua) <100-150>
"""
EXPR = r"Assert failure 'item != NULL' at ..\source\simlib\asyncfilesexist.cpp(54)"
ASSERT = f"[00:00:06]: {EXPR}: Trace follows...\n"
ASSET = "[00:00:05]: Error: Could not find file: anim/farm_plant_gourd.zip\n"


def unpack(envelope):
    head, _, rest = envelope.partition(b"\n")
    eid = json.loads(head)["event_id"]
    parts = []
    while rest:
        header, _, rest = rest.partition(b"\n")
        meta = json.loads(header)
        n = meta["length"]
        assert len(rest) >= n and rest[n:n+1] == b"\n"
        parts.append((meta, rest[:n]))
        rest = rest[n+1:]
    assert parts[0][0]["type"] == "event"
    event = json.loads(parts[0][1])
    assert event["event_id"] == eid
    attachments = {}
    for meta, buf in parts[1:]:
        name = meta["filename"]
        assert meta["type"] == "attachment" and name not in attachments
        assert meta["attachment_type"] == ("event.minidump" if name == "dst.dmp" else "event.attachment")
        attachments[name] = buf
    return event, attachments


class Sink(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        data = self.rfile.read(int(self.headers["content-length"]))
        self.server.received.append((self.path, self.headers, data))
        if self.server.delay:
            time.sleep(self.server.delay)
            self.server.delay = 0
        if self.server.code is None:
            self.close_connection = True
            return
        self.send_response(self.server.code)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *args):
        pass


def native(path):
    return "Z:" + str(path).replace("/", "\\") if WINE else str(path)


@unittest.skipUnless(os.name == "nt", "Windows batch diagnostics")
class TestDiagnose(unittest.TestCase):
    def test_ascii_launcher(self):
        script = (ROOT / "dst/scripts/starvejit-dst-win64-diagnose.bat").read_bytes()
        launcher, marker, _ = script.partition(b"\n#__STARVEJIT_PS__")
        self.assertTrue(marker and launcher.isascii())

    def test_offline_and_loopback(self):
        tmp = tempfile.TemporaryDirectory(prefix="SJ diagnosis ")
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        bin64 = root / "bin64"
        bin64.mkdir()
        (bin64 / "dontstarve_steam_x64.exe").touch()
        dll = bin64 / "dbghelp.dll"
        dll.touch()
        Path(str(dll) + ":Zone.Identifier").write_bytes(
            b"[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=https://example.invalid/?sig=SECRET_URL\r\n")
        injector = root / "starvejit_dst.log"
        injector.write_text("test injector\n", encoding="utf8")
        # Put metadata outside both the first 80 lines and the last 256 KiB.
        head = "[00:00:01]: SteamID: 76561199999999999\n[00:00:01]: [Say] SECRET_CHAT\n"
        head += "".join(f"startup {i}\n" for i in range(100))
        tail = "".join(f"tail {i} {'x' * 1024}\n" for i in range(270))
        (root / "client_log.txt").write_text(head + START * 2 + tail, encoding="utf8")

        httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Sink)
        self.addCleanup(httpd.server_close)
        httpd.received, httpd.code, httpd.delay = [], 200, 0
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        self.addCleanup(httpd.shutdown)
        env = dict(os.environ, SENTRY_DSN=f"http://abc@127.0.0.1:{httpd.server_port}/1",
                   SJ_DIAG_KLEI_DIR=str(root), STARVEJIT_DST_LOG=str(injector),
                   SENTRY_ENVIRONMENT="development", SJ_DIAG_FB_URL="")
        report = root / "report.txt"
        args = ["cmd.exe", "/d", "/c", r"dst\scripts\starvejit-dst-win64-diagnose.bat", root,
                "--no-pause", "--note", "诊断 test", "--out", report]
        offline = subprocess.run([*args, "--no-upload"], cwd=ROOT, env=dict(env, SJ_DIAG_LANG="en"),
                                 capture_output=True, timeout=60, check=True)
        self.assertFalse(httpd.received)
        self.assertEqual(offline.stderr, b"")
        self.assertIn(b"Report saved to:", offline.stdout)
        self.assertNotIn(b"Report ID", offline.stdout)
        self.assertNotIn("正在诊断".encode(), offline.stdout)
        self.assertTrue("DBGHELP_MOTW_PRESENT" in report.read_text(encoding="utf8"))
        env["SJ_DIAG_LANG"] = "zh-CN"
        result = subprocess.run(args, cwd=ROOT, env=env, capture_output=True, timeout=60, check=True)
        self.assertEqual(result.stderr, b"")
        self.assertIn("系统信息和日志将上传至 Sentry。".encode(), result.stdout.splitlines())
        self.assertNotIn(b"Report ID", result.stdout)
        self.assertNotIn(b"DBGHELP_MOTW", result.stdout)
        self.assertLessEqual(len(result.stdout.splitlines()), 6)
        self.assertEqual(len(httpd.received), 1)
        path, _, body = httpd.received[0]
        self.assertEqual(path, "/api/1/envelope/")
        event, files = unpack(body)
        self.assertEqual(result.stdout.splitlines()[-1], ("诊断编号: " + event["event_id"]).encode())
        self.assertEqual(event["extra"]["user_note"], "诊断 test")
        self.assertEqual(event["contexts"]["diagnose"]["loaded_mod_count"], 4)
        self.assertEqual(event["contexts"]["versions"]["starvejit_log_companion"], "1.1.3")
        self.assertTrue(files["diagnosis-report.txt"] == report.read_bytes())
        self.assertTrue(b"intermediate log lines omitted" in files["client_log.txt"])
        for marker in (b"SECRET_URL", b"SECRET_CHAT", b"76561199999999999"):
            self.assertFalse(marker in body or marker in result.stdout)

        report.unlink()
        httpd.code = 503
        failed = subprocess.run(args, cwd=ROOT, env=env, capture_output=True, timeout=60, check=True)
        self.assertTrue(report.is_file())
        self.assertIn("上传失败".encode(), failed.stdout)
        self.assertNotIn("诊断编号".encode(), failed.stdout)
        self.assertNotRegex(failed.stdout, rb"(?m)^[0-9a-f]{32}\r?$")

    def test_wer_event_1001_p3_stale_filtering(self):
        import struct
        tmp = tempfile.TemporaryDirectory(prefix="SJ diag1001 ")
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        bin64 = root / "bin64"
        bin64.mkdir()
        # Build minimal valid AMD64 PE header with Build 765779 TimeDateStamp 0x6b0f537a
        pe = bytearray(512)
        pe[0:2] = b"MZ"
        struct.pack_into("<I", pe, 0x3c, 0x80)
        pe[0x80:0x84] = b"PE\0\0"
        struct.pack_into("<H", pe, 0x84, 0x8664)
        struct.pack_into("<I", pe, 0x88, 0x6b0f537a)
        struct.pack_into("<H", pe, 0x98, 0x20b)
        struct.pack_into("<I", pe, 0x98 + 16, 0x004acb7c)
        struct.pack_into("<I", pe, 0x98 + 56, 0x00773000)
        (bin64 / "dontstarve_steam_x64.exe").write_bytes(bytes(pe))
        # Intentionally leave bin64/dbghelp.dll missing (like STARVEJIT-E #2) to prove
        # Event 1001 P3 PE timestamp alone filters stale APPCRASH records!
        wer_stale = root / "wer_1001_stale.xml"
        wer_stale.write_text("""<Events><Event>
          <System><Provider Name="Windows Error Reporting"/><EventID>1001</EventID><TimeCreated SystemTime="2026-11-30T02:42:09.000Z"/></System>
          <RenderingInfo><Message>事件名称: APPCRASH
问题签名:
P1: dontstarve_steam_x64.exe
P2: 0.0.0.0
P3: 6aff4dc6
P7: c0000374</Message></RenderingInfo>
        </Event></Events>""", encoding="utf8")
        wer_fresh = root / "wer_1001_fresh.xml"
        wer_fresh.write_text("""<Events><Event>
          <System><Provider Name="Windows Error Reporting"/><EventID>1001</EventID><TimeCreated SystemTime="2030-01-01T00:00:00.000Z"/></System>
          <RenderingInfo><Message>事件名称: APPCRASH
问题签名:
P1: dontstarve_steam_x64.exe
P2: 0.0.0.0
P3: 6b0f537a
P7: c0000374</Message></RenderingInfo>
        </Event></Events>""", encoding="utf8")

        httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Sink)
        self.addCleanup(httpd.server_close)
        httpd.received, httpd.code, httpd.delay = [], 200, 0
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        self.addCleanup(httpd.shutdown)
        base_env = dict(os.environ, SENTRY_DSN=f"http://abc@127.0.0.1:{httpd.server_port}/1",
                        SJ_DIAG_KLEI_DIR=str(root), STARVEJIT_DST_LOG=str(root / "missing.log"),
                        SENTRY_ENVIRONMENT="development", SJ_DIAG_FB_URL="", SJ_DIAG_LANG="en")
        args = ["cmd.exe", "/d", "/c", r"dst\scripts\starvejit-dst-win64-diagnose.bat", str(root), "--no-pause"]
        subprocess.run(args, cwd=ROOT, env=dict(base_env, SJ_DIAG_WER_XML=str(wer_stale)),
                       capture_output=True, timeout=60, check=True)
        ev, files = unpack(httpd.received[-1][2])
        self.assertEqual(ev["tags"]["wer.crash"], "no")
        self.assertNotIn("WER_CRASH_FOUND", ev["extra"]["detected_issues"])
        self.assertEqual(ev["contexts"]["diagnose"]["wer_stale_count"], 1)
        self.assertIn(b"old_build_ts=0x6aff4dc6", files["wer-events.txt"])

        subprocess.run(args, cwd=ROOT, env=dict(base_env, SJ_DIAG_WER_XML=str(wer_fresh)),
                       capture_output=True, timeout=60, check=True)
        ev2, _ = unpack(httpd.received[-1][2])
        self.assertEqual(ev2["tags"]["wer.crash"], "yes")
        self.assertIn("WER_CRASH_FOUND", ev2["extra"]["detected_issues"])

    def test_client_priority_and_anchored_version_regex(self):
        # STARVEJIT-X: auto-discovery must prefer Client (322330, dontstarve_steam_x64.exe)
        # over standalone Dedicated Server (343050) even when 343050 has a higher Steam
        # buildid, and numeric mod versions (Version:20260402) must NOT overwrite dst.build.
        tmp = tempfile.TemporaryDirectory(prefix="SJ diagX ")
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        steam = root / "SteamLib"
        steamapps = steam / "steamapps"
        common = steamapps / "common"
        cli_dir = common / "Don't Starve Together"
        srv_dir = common / "Don't Starve Together Dedicated Server"
        (cli_dir / "bin64").mkdir(parents=True)
        (srv_dir / "bin64").mkdir(parents=True)
        (cli_dir / "bin64" / "dontstarve_steam_x64.exe").touch()
        (cli_dir / "bin64" / "dbghelp.dll").touch()
        (srv_dir / "bin64" / "dontstarve_dedicated_server_nullrenderer_x64.exe").touch()
        (steamapps / "appmanifest_322330.acf").write_text(
            '"AppState"\n{\n\t"installdir"\t\t"Don\'t Starve Together"\n\t"buildid"\t\t"99999998"\n\t"StateFlags"\t\t"4"\n}\n',
            encoding="utf8")
        (steamapps / "appmanifest_343050.acf").write_text(
            '"AppState"\n{\n\t"installdir"\t\t"Don\'t Starve Together Dedicated Server"\n\t"buildid"\t\t"99999999"\n\t"StateFlags"\t\t"4"\n}\n',
            encoding="utf8")
        klei = root / "Klei"
        klei.mkdir()
        (klei / "client_log.txt").write_text(
            START + "[00:00:01]: Loading mod: workshop-3352480994 (快捷切换装备) Version:20260402\n",
            encoding="utf8")

        httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Sink)
        self.addCleanup(httpd.server_close)
        httpd.received, httpd.code, httpd.delay = [], 200, 0
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        self.addCleanup(httpd.shutdown)
        env = dict(os.environ, SENTRY_DSN=f"http://abc@127.0.0.1:{httpd.server_port}/1",
                   SJ_DIAG_STEAM_ROOT=str(steam), SJ_DIAG_KLEI_DIR=str(klei),
                   STARVEJIT_DST_LOG=str(root / "missing.log"),
                   SENTRY_ENVIRONMENT="development", SJ_DIAG_FB_URL="", SJ_DIAG_LANG="en")
        args = ["cmd.exe", "/d", "/c", r"dst\scripts\starvejit-dst-win64-diagnose.bat", "--no-pause"]
        subprocess.run(args, cwd=ROOT, env=env, capture_output=True, timeout=60, check=True)
        ev, files = unpack(httpd.received[-1][2])
        self.assertEqual(ev["tags"]["dst.build"], "765779")
        self.assertEqual(ev["contexts"]["versions"]["dst_log_version"], "765779")
        self.assertEqual(ev["contexts"]["versions"]["dst_appmanifest_buildid"], "99999998")
        self.assertNotIn("DBGHELP_MISSING", ev["extra"]["detected_issues"])
        self.assertGreaterEqual(ev["contexts"]["diagnose"]["dst_install_count"], 2)
        self.assertIn(f"[SELECTED DST DIR]: {cli_dir}".encode("utf8"), files["diagnosis-report.txt"])


class TestReporter(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not FIXTURE.exists() or not MONITOR.exists():
            raise RuntimeError(f"Build fixtures with -DSJ_REPORTER_TESTS=ON in {BIN}")
        if (BIN / "dsn.txt").exists():
            raise RuntimeError("Use an isolated test build directory without a staged DSN")
        cls.http = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Sink)
        cls.http.received = []
        threading.Thread(target=cls.http.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls):
        cls.http.shutdown()
        cls.http.server_close()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.http.code = 200
        self.http.delay = 0
        self.dsn = f"http://abc@127.0.0.1:{self.http.server_port}/1"
        self.env = dict(os.environ, LOCALAPPDATA=native(self.cwd), SJ_TEST_LOCALAPPDATA=native(self.cwd), HOME=str(self.cwd),
                        XDG_CONFIG_HOME=str(self.cwd), XDG_CACHE_HOME=str(self.cwd),
                        SENTRY_DSN=self.dsn, SENTRY_ENVIRONMENT="development", WINEDEBUG="-all")
        self.env.pop("STARVEJIT_REPORTS", None)
        self.env.pop("SJ_TEST_SOCKET", None)
        if WINE:
            if not self.env.get("WINEPREFIX"):
                raise RuntimeError("Set an isolated WINEPREFIX for Wine tests")
            self.env["HOME"] = os.environ["HOME"]
        self.settings = self.cwd / "StarveJIT"
        self.cache = self.settings / "development/cache"

    def cli(self, flag, **settings):
        with tempfile.TemporaryFile() as output:
            result = subprocess.run([*PREFIX, MONITOR, flag], env={**self.env, **settings},
                                    cwd=self.cwd, stdout=output, stderr=output, timeout=30)
            output.seek(0)
            msg = output.read().decode(errors="replace").strip()
        self.assertEqual(result.returncode, 0, msg[:240])
        return msg.splitlines()[-1] if msg else ""

    def run_case(self, mode="clean", body="", role=ROLE, stale=False, later=None, enabled=None,
                 prefix=START, no_page=False, expected=0, during=None, shard=None, parallel=False,
                 coarse=False, fixture_bin=None, monitor_bin=None):
        work = self.cwd / shard if shard else self.cwd
        work.mkdir(exist_ok=True)
        if not parallel:
            self.http.received.clear()
        env = self.env.copy()
        if enabled is not None:
            env["STARVEJIT_REPORTS"] = enabled
        log = work / f"{role}_log.txt"
        if stale:
            log.write_text(prefix + body, encoding="utf8")
            os.utime(log, (1, 1))
        page = work / "telemetry.bin"
        with tempfile.TemporaryFile() as output, subprocess.Popen(
                [*PREFIX, fixture_bin or FIXTURE, mode, role], cwd=work, env=env, stdin=subprocess.PIPE,
                stdout=subprocess.PIPE, stderr=output) as child:
            try:
                pid = int(child.stdout.readline().strip())
                if not stale:
                    log.write_text(prefix + body, encoding="utf8")
                    if coarse:
                        seconds=int(log.stat().st_mtime)
                        os.utime(log,(seconds,seconds))
                (work / "injector.log").write_text(
                    f"[StarveJIT pid={pid+1}] other process\n" +
                    f"[StarveJIT pid={pid}] native bridge ready\n" * 3, encoding="utf8")
                cmd = [*PREFIX, monitor_bin or MONITOR, "--watch", str(pid), native(log), role, "on"]
                if not no_page:
                    cmd.append(native(page))
                watcher = subprocess.Popen(cmd, cwd=work, env=env, stdout=output, stderr=output)
                try:
                    time.sleep(.45 if WINDOWS else .16)
                    if during:
                        during()
                    if later is not None:
                        time.sleep(1.05)
                        with log.open("a", encoding="utf8") as handle:
                            handle.write(later)
                        time.sleep(.16)
                    child.stdin.write(b"x")
                    child.stdin.close()
                    child.wait(timeout=20)
                    if mode == "chain":
                        self.assertEqual(child.returncode, 73)
                    watcher.wait(timeout=20)
                    output.seek(0)
                    self.assertEqual(watcher.returncode, expected, output.read()[:500])
                finally:
                    if watcher.poll() is None:
                        watcher.kill()
                    watcher.wait()
            finally:
                if child.poll() is None:
                    child.kill()
        if parallel:
            return
        reports = []
        for path, headers, data in self.http.received:
            self.assertEqual(path, "/api/1/envelope/")
            self.assertEqual(headers["Content-Type"], "application/x-sentry-envelope")
            self.assertIn("sentry_version=7, sentry_key=abc, sentry_client=starvejit-reporter/",
                          headers["X-Sentry-Auth"])
            event, attachments = unpack(data)
            self.assertRegex(event["event_id"], r"^[a-f0-9]{12}4[a-f0-9]{3}[89ab][a-f0-9]{15}$")
            self.assertNotIn("starvejit-timeline.txt", attachments)
            self.assertNotIn("transaction",event)
            self.assertEqual(event["environment"], "development")
            self.assertRegex(event["release"], r"^starvejit@\d+\.\d+\.\d+")
            self.assertFalse(set(event["extra"]) - {"mods", "related_lua", "traceback_count"})
            reports.append((event,attachments))
        return reports

    def single(self, fault, *args, **kwargs):
        events = self.run_case(*args, **kwargs)
        self.assertEqual(len(events), 1, [e["tags"]["fault"] for e, _ in events])
        event, files = events[0]
        self.assertEqual(event["tags"]["fault"], fault)
        self.assertEqual(event["level"], "error" if fault in ("LuaError","GameHang") else "fatal")
        self.assertEqual(event["fingerprint"][0], fault)
        self.assertEqual("exception" in event, "dst.dmp" not in files)
        self.assertEqual("message" in event, "dst.dmp" in files)
        return event, files

    def test_toggle_and_disabled(self):
        self.assertEqual(self.cli("--status"), "enabled")
        self.assertEqual(self.run_case(), [])
        self.assertFalse((self.cwd/"telemetry.bin").exists())
        self.assertEqual(self.run_case(body=LUA, stale=True), [])
        for value in ("0","False","no","OFF"):
            self.assertEqual(self.cli("--status", STARVEJIT_REPORTS=value), "disabled")
        self.assertEqual(self.run_case(body=LUA, enabled="0"), [])
        self.cli("--disable")
        self.assertTrue((self.settings/"reporting.disabled").exists())
        self.assertEqual(self.cli("--status"), "disabled")
        self.assertEqual(self.run_case(body=LUA), [])
        for value in ("1","True","ON","yes"):
            self.assertEqual(self.cli("--status",STARVEJIT_REPORTS=value), "enabled")
        self.single("LuaError",body=LUA,enabled="yes")
        self.cli("--enable")
        self.assertEqual(self.cli("--status"), "enabled")
        self.assertEqual(self.run_case(body=LUA, during=lambda: self.cli("--disable")), [])

    def test_build_from_log(self):
        e,_=self.single("LuaError",body=LUA,prefix=START.replace("765779","881122"))
        self.assertEqual(e["tags"]["dst.build"],"881122")
        e,_=self.single("LuaError",body=LUA,prefix="")
        self.assertEqual(e["tags"]["dst.build"],"765779")

    @unittest.skipIf(WINDOWS,"Linux log timestamps")
    def test_coarse_log_timestamp(self):
        self.single("LuaError",body=LUA,coarse=True)
        self.assertEqual(self.run_case(body=LUA,stale=True),[])

    def test_lua_and_contexts(self):
        same = LUA.replace("100042","899991").replace("0xdeadbeef","0xABCDEF12")
        e, files = self.single("LuaError",body=LUA+same)
        self.assertEqual(set(files),{f"{ROLE}_log.txt","starvejit.log"})
        self.assertNotIn(b"other process", files["starvejit.log"])
        self.assertEqual(files["starvejit.log"].count(b"native bridge ready"),1)
        self.assertIn(b"[x3]",files["starvejit.log"])
        self.assertEqual(e["extra"]["traceback_count"],2)
        mods=e["extra"]["mods"]
        self.assertEqual(mods,{"workshop-1234567890":"Name @ α @ 1.2.3",
                               "workshop-2130351510":"Auto Refuel @ 25-6-24", "InventoryLocal":"本地模组 @ dev-测试"})
        ex=e["exception"]["values"][0]
        self.assertEqual(ex["value"], MSG)
        self.assertNotIn("100042",e["fingerprint"][1])
        self.assertNotIn("deadbeef",e["fingerprint"][1])
        frames=ex["stacktrace"]["frames"]
        self.assertEqual([f["filename"] for f in frames],
                         ["scripts/update.lua","(tail call)","[C]","../mods/workshop-1234567890/modmain.lua"])
        self.assertEqual(frames[-1]["function"],"DoRefuel")
        self.assertEqual(frames[-1]["vars"],{"inst":"100042 - wilson (valid:true)","x":"42"})
        self.assertEqual(frames[-2]["function"], "GetPosition")
        tags=e["tags"]
        self.assertEqual(tags["dst.build"],"765779")
        self.assertEqual(tags["dst.role"],ROLE)
        self.assertEqual(tags["companion"],"1.1.3")
        self.assertEqual(tags["dst.platform"],"proton" if WINE else "windows" if WINDOWS else "linux")
        self.assertEqual(tags["log_attached"],"true")
        self.assertNotIn("steam.build", tags)
        c=e["contexts"]
        self.assertEqual(c["device"]["arch"],"x86_64")
        self.assertGreater(c["device"]["memory_size"],0)
        self.assertIn("version",c["os"])
        self.assertIn("kernel_version" if not WINDOWS else "build",c["os"])
        if WINE:self.assertIn("wine_version",c["os"])
        if WINDOWS:
            self.assertEqual(c["gpu"]["name"],"Test GPU 123")
            self.assertEqual(c["gpu"]["threaded_renderer"],"on")
        else:
            self.assertNotIn("gpu",c)
            self.assertEqual(tags["mjit"],"active")
        self.assertEqual(c["dst"]["mod_count"],3)
        self.assertEqual(c["dst"]["steam_build"],"27075228")
        self.assertNotIn("unresponsive_seconds",c["dst"])
        sj=c["starvejit"]
        self.assertEqual(sj["gc_total_mib"],123)
        self.assertEqual(sj["traces_compiled"],444)
        self.assertEqual(sj["mcode_used_kib"],6)
        self.assertEqual(sj["mjit_compiled_funcs"],31)
        self.assertEqual(sj["mjit_mcode_kib"],4)
        self.assertEqual(sj["last_trace"]["number"],42)
        self.assertEqual(sj["active_patches"],"fixture,bridge")
        self.assertEqual(sj["engine_version"],e["release"].split("@")[1])

    def test_folding(self):
        body = "".join(f"[00:00:0{i}]: repeat\n" for i in range(4,8))
        body += ("two-a\ntwo-b\n"*36)+("three-a\nthree-b\nthree-c\n"*20)
        body += "".join(f"[00:01:00]: distinct line {i:08d} " + "!"*222 + "\n" for i in range(2500))
        body += "end of log\n" + LUA
        _,files=self.single("LuaError",body=body)
        log=files[f"{ROLE}_log.txt"]
        self.assertIn(b"ordinary unclassified diagnostic",log)
        self.assertIn(b"repeat  [x4, last 00:00:07]",log)
        self.assertIn(b"two-b  [x36]",log)
        self.assertIn(b"three-b  [x20]",log)
        self.assertIn(b"lines omitted",log)
        self.assertIn(b"end of log",log)
        self.assertLess(len(log),290*1024)

    def test_fold_across_startup_boundary(self):
        body="".join(f"line {i}\n" for i in range(79))+"a\nb\nc\n"*15+LUA
        _,files=self.single("LuaError",body=body,prefix="")
        log=files[f"{ROLE}_log.txt"]
        self.assertIn(b"a  [x15]\nb  [x15]\nc  [x15]",log)

    def test_assertion_and_related_lua(self):
        e,files=self.single("DSTAssertion",body=LUA+LUA+ASSET*3+ASSERT)
        self.assertEqual(e["exception"]["values"][0]["value"],EXPR)
        self.assertEqual(e["fingerprint"],["DSTAssertion","asyncfilesexist.cpp:54 anim/farm_plant_gourd.zip"])
        self.assertNotIn("assertion",e["contexts"]["dst"])
        self.assertEqual(e["contexts"]["dst"]["last_missing_asset"],"anim/farm_plant_gourd.zip")
        self.assertEqual(len(e["extra"]["related_lua"]),1)
        self.assertEqual(e["extra"]["related_lua"][0]["count"],2)
        self.assertEqual(files[f"{ROLE}_log.txt"].count(b"farm_plant_gourd"),1)

    def test_no_duplicate_across_polls(self):
        events=self.run_case(body=LUA,later=LUA+LUA.replace(":42",":77")+ASSERT)
        self.assertEqual([e["tags"]["fault"] for e,_ in events],["LuaError","DSTAssertion"])
        related=events[1][0]["extra"]["related_lua"]
        self.assertEqual(len(related),1)
        self.assertEqual(related[0]["frames"][-1]["lineno"],77)

    def test_report_quota(self):
        body="".join(LUA.replace(":42",":"+str(i+1)) for i in range(10))
        events=self.run_case(body=body,later=ASSERT)
        self.assertEqual([e["tags"]["fault"] for e,_ in events],["LuaError"]*6+["DSTAssertion"])

        related=events[-1][0]["extra"]["related_lua"]
        self.assertEqual([t["frames"][-1]["lineno"] for t in related],[7,8,9,10])

    def test_verbatim_paths_and_recursive_frames(self):
        path = r"C:\My Mods\workshop-555555\花 朵.lua"
        body = f"""[00:00:04]: {path}:37: object 100001 from workshop-555555 at 0xbeef
LUA ERROR stack traceback:
{path}:37 in (local) foo (Lua) <1-39>
    x = first
    x = second
{path}:37 in (local) foo (Lua) <1-39>
    x = third
=[C] in (field) pcall (C)
"""
        e,_=self.single("LuaError",body=body)
        ex=e["exception"]["values"][0]
        self.assertEqual(ex["value"],"object 100001 from workshop-555555 at 0xbeef")
        self.assertIn("workshop-555555",e["fingerprint"][1])
        frames=ex["stacktrace"]["frames"]
        self.assertEqual([f["filename"] for f in frames],["[C]",path,path])
        self.assertEqual(frames[-1]["vars"],{"x":"first","x#2":"second"})
        self.assertEqual(frames[-2]["vars"],{"x":"third"})

    def test_different_mod_callers(self):
        body="[00:00:04]: scripts/a.lua:4: oops\nLUA ERROR stack traceback:\n../mods/NAME/main.lua:9 in (local) f (Lua)\n"
        events=self.run_case(body=body.replace("NAME","one")+body.replace("NAME","two"))
        self.assertEqual(len(events),2)
        self.assertNotEqual(events[0][0]["fingerprint"],events[1][0]["fingerprint"])

    def test_lua_error_dedup_and_modsafestartup_frames(self):
        # 1. Verbatim STARVEJIT-17..1B pattern (MOD ERROR + unstamped modimport + file(line,col) + CRSM)
        c1 = """[00:02:03]: MOD ERROR: fumoqianghuaS (【附魔-强化S】): Mod: fumoqianghuaS (【附魔-强化S】)  Error loading mod!
[string "scripts/mods.lua"]:310: Error in modimport: fumoqianghuaS (【附魔-强化S】) importing postinit/monster_skill_effects.lua!
[string "../mods/fumoqianghuaS/postinit/monster_skill_..."]:3077: main function has more than 200 local variables
LUA ERROR stack traceback:
        =[C] in function 'error'
        scripts/mods.lua(310,1) in function 'modimport'
        ../mods/fumoqianghuaS/main/bj_main.lua(124,1) in function 'result'
        ../mods/fumoqianghuaS/modmain.lua(38,1) in main chunk
        =[C] in function 'xpcall'
[00:02:03]: [string "scripts/mods.lua"]:310: Error in modimport: fumoqianghuaS (【附魔-强化S】) importing postinit/monster_skill_effects.lua!
[string "../mods/fumoqianghuaS/postinit/monster_skill_..."]:3077: main function has more than 200 local variables
LUA ERROR stack traceback:
        =[C] in function 'error'
        scripts/mods.lua(310,1) in function 'modimport'
        ../mods/fumoqianghuaS/main/bj_main.lua(124,1) in function 'result'
        ../mods/fumoqianghuaS/modmain.lua(38,1) in main chunk
        =[C] in function 'xpcall'
[00:02:03]: [CRSM] OnDisplayError\t
[00:02:03]: ERROR\t[string "scripts/mods.lua"]:310: Error in modimport: fumoqianghuaS (【附魔-强化S】) importing postinit/monster_skill_effects.lua!
[string "../mods/fumoqianghuaS/postinit/monster_skill_..."]:3077: main function has more than 200 local variables
LUA ERROR stack traceback:
        =[C] in function 'error'
        scripts/mods.lua(310,1) in function 'modimport'
        ../mods/fumoqianghuaS/main/bj_main.lua(124,1) in function 'result'
        ../mods/fumoqianghuaS/modmain.lua(38,1) in main chunk
        =[C] in function 'xpcall'
[00:02:03]: ----------Lua Error Start----------\t
[00:02:03]: [string "scripts/mods.lua"]:310: Error in modimport: fumoqianghuaS (【附魔-强化S】) importing postinit/monster_skill_effects.lua!\t
[00:02:03]: [string "../mods/fumoqianghuaS/postinit/monster_skill_..."]:3077: main function has more than 200 local variables
LUA ERROR stack traceback:
        =[C] in function 'error'
        scripts/mods.lua(310,1) in function 'modimport'
        ../mods/fumoqianghuaS/main/bj_main.lua(124,1) in function 'result'
        ../mods/fumoqianghuaS/modmain.lua(38,1) in main chunk
        =[C] in function 'xpcall'
"""
        e, _ = self.single("LuaError", body=c1)
        ex = e["exception"]["values"][0]
        self.assertEqual(ex["value"], "main function has more than 200 local variables")
        files = [f["filename"] for f in ex["stacktrace"]["frames"]]
        self.assertIn("../mods/fumoqianghuaS/modmain.lua", files)
        self.assertIn("../mods/fumoqianghuaS/main/bj_main.lua", files)
        self.assertIn("scripts/mods.lua", files)

        # 2. Verbatim STARVEJIT-1D..1H pattern (truncated locals + CRSM ERROR\t + TRACEBACK\t# + chunked waiting2hm)
        c2 = """[00:15:14]: [string "scripts/entityscript.lua"]:1382: attempt to index field 'Transform' (a nil value)
LUA ERROR stack traceback:
scripts/entityscript.lua:1382 in (method) GetPosition (Lua) <1381-1383>
   self (valid:true) =
      GUID = 153252
      action
[00:15:14]: [CRSM] OnDisplayError\t
[00:15:14]: ERROR\t[string "scripts/entityscript.lua"]:1382: attempt to index field 'Transform' (a nil value)
LUA ERROR stack traceback:
    scripts/entityscript.lua:1382 in (method) GetPosition (Lua) <1381-1383>
    scripts/componentactions.lua:2281 in (local) collector (Lua) <2272-2290>
    scripts/componentactions.lua:3245 in (method) CollectActions (Lua) <3236-3263>
    =(tail call):-1 in ()  (tail) <-1--1>
    ../mods/workshop-3807703087/scripts/alignmenthooks.lua:418 in (method) GetEquippedItemActions (Lua) <412-426>
[00:15:14]: TRACEBACK\t#[string "scripts/entityscript.lua"]:1382: attempt to index field 'Transform' (a nil value)
#LUA ERROR stack traceback:
@scripts/entityscript.lua:1382 in (method) GetPosition (Lua) <1381-1383>
   tick2hm = 13408\t
[00:15:14]:    waiting2hm = table: 0x0c7efda0
   bucket2hm = nil
[00:15:14]: ----------Lua Error Start----------\t
[00:15:14]: [string "scripts/entityscript.lua"]:1382: attempt to index field 'Transform' (a nil value)\t
[00:15:14]: #[string "scripts/entityscript.lua"]:1382: attempt to index field 'Transform' (a nil value)
#LUA ERROR stack traceback:
"""
        e2, _ = self.single("LuaError", body=c2)
        ex2 = e2["exception"]["values"][0]
        self.assertEqual(ex2["value"], "attempt to index field 'Transform' (a nil value)")
        files2 = [f["filename"] for f in ex2["stacktrace"]["frames"]]
        self.assertIn("../mods/workshop-3807703087/scripts/alignmenthooks.lua", files2)
        self.assertIn("scripts/componentactions.lua", files2)

        # 3. Verbatim STARVEJIT-Y/Z pattern (MOD ERROR + unstamped require + (164,1) in main chunk)
        c3 = """[00:00:47]: MOD ERROR: workshop-343753877 (Status Announcements): Mod: workshop-343753877 (Status Announcements)  Error loading mod!
[string "../mods/workshop-343753877/modmain.lua"]:164: module 'statusannouncer' not found:
\tno file 'scripts\\statusannouncer.lua'
LUA ERROR stack traceback:
        =[C] in function 'require'
        ../mods/workshop-343753877/modmain.lua(164,1) in main chunk
        =[C] in function 'xpcall'
[00:00:48]: [string "../mods/workshop-343753877/modmain.lua"]:164: module 'statusannouncer' not found:
\tno file 'scripts\\statusannouncer.lua'
LUA ERROR stack traceback:
        =[C] in function 'require'
        ../mods/workshop-343753877/modmain.lua(164,1) in main chunk
        =[C] in function 'xpcall'
"""
        e3, _ = self.single("LuaError", body=c3)
        ex3 = e3["exception"]["values"][0]
        self.assertEqual(ex3["value"], "module 'statusannouncer' not found:")
        self.assertIn("../mods/workshop-343753877/modmain.lua", [f["filename"] for f in ex3["stacktrace"]["frames"]])

        # 4. Verbatim STARVEJIT-2P/2Q pattern: CRSM block with stamped
        # "[ts]: LUA ERROR stack traceback:" must NOT emit a phantom
        # "Lua runtime error" duplicate alongside the real error.
        c4 = """[00:00:50]: MOD ERROR: workshop-3783735406 (信息卡片): Mod: workshop-3783735406 (信息卡片)  Error loading mod!
[string "../mods/workshop-3783735406/modmain.lua"]:1: attempt to call local 'v' (a nil value)
LUA ERROR stack traceback:
        ../mods/workshop-3783735406/modmain.lua(1,1)
        =(tail call) ?
        =[C] in function 'xpcall'
        scripts/util.lua(790,1) in function 'RunInEnvironment'
[00:00:50]: ----------Lua Error Start----------\t
[00:00:50]: [string "../mods/workshop-3783735406/modmain.lua"]:1: attempt to call local 'v' (a nil value)\t
[00:00:50]: LUA ERROR stack traceback:
        ../mods/workshop-3783735406/modmain.lua(1,1)
        =(tail call) ?
        =[C] in function 'xpcall'
        scripts/util.lua(790,1) in function 'RunInEnvironment'
[00:00:50]: ERROR\t[string "../mods/workshop-3783735406/modmain.lua"]:1: attempt to call local 'v' (a nil value)
[00:00:50]: TRACEBACK\t../mods/workshop-3783735406/modmain.lua(1,1)
[00:00:50]: ----------Lua Error End----------\t
"""
        e4, _ = self.single("LuaError", body=c4)
        ex4 = e4["exception"]["values"][0]
        self.assertEqual(ex4["value"], "attempt to call local 'v' (a nil value)")
        self.assertIn("../mods/workshop-3783735406/modmain.lua", [f["filename"] for f in ex4["stacktrace"]["frames"]])

        # 5. CRSM summary wrapping a vanilla scripts/... stamped error line +
        # stamped LUA ERROR stack traceback must also stay inside in_crsm_summary.
        c5 = """[00:01:12]: scripts/entityscript.lua:1382: attempt to index field 'Transform' (a nil value)
LUA ERROR stack traceback:
        scripts/entityscript.lua:1382 in (method) GetPosition (Lua) <1381-1383>
[00:01:12]: ----------Lua Error Start----------\t
[00:01:12]: scripts/entityscript.lua:1382: attempt to index field 'Transform' (a nil value)\t
[00:01:12]: LUA ERROR stack traceback:
        scripts/entityscript.lua:1382 in (method) GetPosition (Lua) <1381-1383>
[00:01:12]: ----------Lua Error End----------\t
"""
        e5, _ = self.single("LuaError", body=c5)
        self.assertEqual(e5["exception"]["values"][0]["value"], "attempt to index field 'Transform' (a nil value)")

        # 6. Verbatim STARVEJIT-4N/4P pattern: multiline inCaseOfPanic local var
        # inside scripts/stacktrace.lua must NOT split into a second raw [string "..."] error
        # or duplicate the embedded tab-indented frames.
        c6 = """[00:16:49]: [string "../mods/workshop-3680356206/modmain.lua"]:98: attempt to call method 'IsValid' (a nil value)
LUA ERROR stack traceback:
scripts/stacktrace.lua:125 in (method) IsValid (Lua) <122-127>
   err = [string "../mods/workshop-3680356206/modmain.lua"]:98: attempt to call method 'IsValid' (a nil value)
   inCaseOfPanic = [string "../mods/workshop-3680356206/modmain.lua"]:98: attempt to call method 'IsValid' (a nil value)
LUA ERROR stack traceback:
\tscripts/stacktrace.lua:124 in (method) IsValid (Lua) <122-127>
\t../mods/workshop-3680356206/modmain.lua:98 in (upvalue) IsOwnedCasket (Lua) <96-112>
\t../mods/worksho [**truncated**]
../mods/workshop-3680356206/modmain.lua:98 in (upvalue) IsOwnedCasket (Lua) <96-112>
   self = table: 0x9f2bc3d8
../mods/workshop-3680356206/modmain.lua:116 in (upvalue) FindOwnedCasket (Lua) <114-135>
"""
        e6, _ = self.single("LuaError", body=c6)
        ex6 = e6["exception"]["values"][0]
        self.assertEqual(ex6["value"], "attempt to call method 'IsValid' (a nil value)")
        frames6 = ex6["stacktrace"]["frames"]
        linenos6 = [(f["filename"], f["lineno"]) for f in frames6]
        self.assertNotIn(("scripts/stacktrace.lua", 124), linenos6)
        self.assertIn(("scripts/stacktrace.lua", 125), linenos6)
        self.assertIn(("../mods/workshop-3680356206/modmain.lua", 116), linenos6)

        # 7. Verbatim STARVEJIT-4C/4D pattern: Insight SetGlobalErrorWidget re-dump
        # must NOT emit a duplicate [workshop-... (Insight)]-prefixed Sentry issue.
        c7 = """[00:33:50]: [string "scripts/widgets/widget.lua"]:364: attempt to index field 'inst' (a nil value)
LUA ERROR stack traceback:
scripts/widgets/widget.lua:364 in (method) Kill (Lua) <352-375>
../mods/workshop-3846094815/modmain.lua:3277 in (local) FitEquipmentTooltip (Lua) <3250-3300>
[00:33:50]: [workshop-2189004162 (Insight)]:\tA crash has occured (THIS DOES NOT MEAN IT WAS INSIGHT, this is just Insight logging the crash)
[00:33:50]: [workshop-2189004162 (Insight)]:\t\tTitle:\t警告！
[00:33:50]: [workshop-2189004162 (Insight)]:\t\tText:\t[string "scripts/widgets/widget.lua"]:364: attempt to index field 'inst' (a nil value)
LUA ERROR stack traceback:
scripts/widgets/widget.lua:364 in (method) Kill (Lua) <352-375>
../mods/workshop-3846094815/modmain.lua:3277 in (local) FitEquipmentTooltip (Lua) <3250-3300>
"""
        e7, _ = self.single("LuaError", body=c7)
        self.assertEqual(e7["exception"]["values"][0]["value"], "attempt to index field 'inst' (a nil value)")
        self.assertNotIn("traceback_count", e7["extra"])

        # 8. Standalone Insight Text:\t prefix without the wrapper header must still
        # strip the prefix and dedup with Klei's original error via identical fingerprint.
        c8 = """[00:33:50]: [string "scripts/widgets/widget.lua"]:364: attempt to index field 'inst' (a nil value)
LUA ERROR stack traceback:
scripts/widgets/widget.lua:364 in (method) Kill (Lua) <352-375>
[00:33:51]: [workshop-2189004162 (Insight)]:\t\tText:\t[string "scripts/widgets/widget.lua"]:364: attempt to index field 'inst' (a nil value)
LUA ERROR stack traceback:
scripts/widgets/widget.lua:364 in (method) Kill (Lua) <352-375>
"""
        e8, _ = self.single("LuaError", body=c8)
        self.assertEqual(e8["exception"]["values"][0]["value"], "attempt to index field 'inst' (a nil value)")
        self.assertEqual(e8["extra"]["traceback_count"], 2)

    def test_post_header_lua_error_and_stale_prev_body(self):
        # STARVEJIT-48..4K: an unrelated stamped line from an earlier second MUST NOT
        # poison LUA ERROR stack traceback:, and the actual error message printed on
        # the line immediately after LUA ERROR stack traceback: MUST be captured.
        c_a = (
            "[00:18:03]: Cheak FNC\t\n"
            "[00:18:21]: LUA ERROR stack traceback:\n"
            "bad argument #3 to 'OverrideSkinSymbol' (string expected, got nil)\t\n"
        )
        c_b = (
            "[00:37:02]: [hslot][perf] scroll-open prefab=hslot_container ctor=0.00ms\n"
            "[00:37:11]: LUA ERROR stack traceback:\n"
            "bad argument #3 to 'OverrideSkinSymbol' (string expected, got nil)\t\n"
        )
        e_a, _ = self.single("LuaError", body=c_a)
        e_b, _ = self.single("LuaError", body=c_b)
        expected = "bad argument #3 to 'OverrideSkinSymbol' (string expected, got nil)"
        self.assertEqual(e_a["exception"]["values"][0]["value"], expected)
        self.assertEqual(e_b["exception"]["values"][0]["value"], expected)
        self.assertEqual(e_a["fingerprint"], e_b["fingerprint"])

        # Even if an unrelated log line shares the exact same timestamp, the
        # post-header error line must override the speculative fallback.
        c_same_sec = (
            "[00:18:21]: [hslot][perf] scroll-open prefab=hslot_container ctor=0.00ms\n"
            "[00:18:21]: LUA ERROR stack traceback:\n"
            "bad argument #3 to 'OverrideSkinSymbol' (string expected, got nil)\n"
            "=[C]:-1 in (method) OverrideSkinSymbol (C) <-1--1>\n"
            "../mods/workshop-345692228/scripts/musha.lua:204 in (local) apply (Lua) <190-220>\n"
        )
        e_same, _ = self.single("LuaError", body=c_same_sec)
        self.assertEqual(e_same["exception"]["values"][0]["value"], expected)
        self.assertIn("../mods/workshop-345692228/scripts/musha.lua",
                      [f["filename"] for f in e_same["exception"]["values"][0]["stacktrace"]["frames"]])

        # A genuine same-second non-location error message BEFORE the traceback
        # (with frames immediately following) must still be preserved.
        c_pre = (
            "[00:10:05]: not enough memory\n"
            "LUA ERROR stack traceback:\n"
            "scripts/foo.lua:12 in (local) bar (Lua) <10-20>\n"
        )
        e_pre, _ = self.single("LuaError", body=c_pre)
        self.assertEqual(e_pre["exception"]["values"][0]["value"], "not enough memory")

        # A stale earlier-second line with NO post-header error message must NOT
        # leak into the LuaError message.
        c_stale_only = (
            "[00:10:01]: unrelated mod print\n"
            "[00:10:05]: LUA ERROR stack traceback:\n"
            "scripts/foo.lua:12 in (local) bar (Lua) <10-20>\n"
        )
        e_stale, _ = self.single("LuaError", body=c_stale_only)
        self.assertEqual(e_stale["exception"]["values"][0]["value"], "Lua runtime error")

    def test_logupload_trace_block_and_unstamped_prev_clear(self):
        # STARVEJIT-6J: non-fatal LogUpLoad diagnostic dump blocks
        # (----ErrorTraceStart By LogUpLoad--- .. ----ErrorTraceEnd By LogUpLoad---)
        # must emit zero LuaError reports, while real LuaErrors immediately
        # following ----ErrorTraceEnd By LogUpLoad--- (even same-second) MUST
        # still be captured, and intervening unstamped lines must clear
        # prev_stamped_body so a later unstamped traceback never adopts an
        # unrelated earlier stamped line like "Level: 1 Function Info:".
        logupload_block = (
            "[03:55:49]: ----ErrorTraceStart By LogUpLoad---\n"
            "[03:55:49]: Level: 1 Function Info:\n"
            "\tsource : scripts/stacktrace.lua\n"
            "\tname : _TRACEBACK\n"
            "\t\tLocal err : nil\n"
            "\t\tLocal inCaseOfPanic : nil\n"
            "LUA ERROR stack traceback:\n"
            "\tscripts/stacktrace.lua:124 in (global) _TRACEBACK (Lua) <122-127>\n"
            "\tscripts/prefabs/heatrock.lua:34 in (method) OnRemoveEntity (Lua) <31-36>\n"
            "Level: 2 Function Info:\n"
            "\tsource : scripts/prefabs/heatrock.lua\n"
            "[03:55:49]: Level: 1 Function Info:\n"
            "\tsource : scripts/stacktrace.lua\n"
            "\t\tLocal err : nil\n"
            "\t\tLocal inCaseOfPanic : nil\n"
            "LUA ERROR stack traceback:\n"
            "\tscripts/stacktrace.lua:124 in (global) _TRACEBACK (Lua) <122-127>\n"
            "\tscripts/prefabs/heatrock.lua:34 in (method) OnRemoveEntity (Lua) <31-36>\n"
            "[03:55:49]: \n"
            "\t\t\t\taction : table: 0x1ec01378,\n"
            "[03:55:49]: \t\t\t\ttags : table: 0x028e6bc7d8,\n"
            "[03:55:49]: \t\t\t}\n"
            "[03:55:49]: ----ErrorTraceEnd By LogUpLoad---\n"
        )
        # 1. Non-fatal LogUpLoad trace dump alone -> zero reports.
        self.assertEqual(
            self.run_case(body=logupload_block + "[03:55:49]: Invalid RPC sender list\n"),
            [],
        )

        # 2. Real standard LuaError immediately after LogUpLoad end (same second) -> captured.
        real_after = (
            '[03:55:49]: [string "../mods/workshop-1234567890/modmain.lua"]:42: real crash after dump\n'
            "LUA ERROR stack traceback:\n"
            "../mods/workshop-1234567890/modmain.lua:42 in (local) DoRefuel (Lua) <38-55>\n"
        )
        e_std, _ = self.single("LuaError", body=logupload_block + real_after)
        ex_std = e_std["exception"]["values"][0]
        self.assertEqual(ex_std["value"], "real crash after dump")
        self.assertIn(
            "../mods/workshop-1234567890/modmain.lua",
            [f["filename"] for f in ex_std["stacktrace"]["frames"]],
        )

        # 3. Real reversed-header LuaError immediately after LogUpLoad end (same second) -> captured.
        reversed_after = (
            "[03:55:49]: LUA ERROR stack traceback:\n"
            "bad argument #3 to 'OverrideSkinSymbol' (string expected, got nil)\n"
            "=[C]:-1 in (method) OverrideSkinSymbol (C) <-1--1>\n"
            "../mods/workshop-345692228/scripts/musha.lua:204 in (local) apply (Lua) <190-220>\n"
        )
        e_rev, _ = self.single("LuaError", body=logupload_block + reversed_after)
        self.assertEqual(
            e_rev["exception"]["values"][0]["value"],
            "bad argument #3 to 'OverrideSkinSymbol' (string expected, got nil)",
        )

        # 4. Unstamped lines before an unstamped traceback (without LogUpLoad markers)
        # must clear prev_stamped_body so "Level: 1 Function Info:" is never adopted.
        unstamped_sep = (
            "[03:55:49]: Level: 1 Function Info:\n"
            "\tsource : scripts/stacktrace.lua\n"
            "\t\tLocal err : nil\n"
            "LUA ERROR stack traceback:\n"
            "\tscripts/foo.lua:12 in (local) bar (Lua) <10-20>\n"
        )
        e_sep, _ = self.single("LuaError", body=unstamped_sep)
        self.assertEqual(e_sep["exception"]["values"][0]["value"], "Lua runtime error")

    def test_console_typo_noise_filter(self):
        # ExecuteConsoleCommand() runs pcall(fn) + nolineprint(r) with NO
        # "LUA ERROR stack traceback:" block. Suppress header-only remote console
        # errors (same timestamp as ReceiveRemoteExecute / Remote execute:) and
        # local inline [string "..."]:1 snippets, while preserving real load-time
        # .lua errors and all errors with a stack traceback.

        # 1a. Remote console typo with inline snippet + intermediate print line
        #     on same timestamp, followed by a later stamped line -> suppressed.
        remote_inline = (
            '[00:08:21]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute(c_findnext("pond",10):Remove())\n'
            "[00:08:21]: Could not find any objects matching 'pond'.\n"
            '[00:08:21]: [string "c_findnext("pond",10):Remove()"]:1: attempt to index a nil value\n'
            "[00:08:22]: Sim unpaused\n"
        )
        self.assertEqual(self.run_case(body=remote_inline), [])

        # 1b. Remote console calling into a .lua mod file (STARVEJIT-85) with NO
        #     traceback on same timestamp -> suppressed BOTH with a following line
        #     on a different second AND at EOF (very last line of log).
        remote_lua_eof = (
            "[00:05:12]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute("
            "TheSim:FindEntities(c.Transform:GetWorldPosition(),30,{'_combat'}))\n"
            '[00:05:12]: [string "../mods/workshop-3193922031/postinit/sim.lua"]:175: '
            "bad argument #3 to '_FindEntities' (number expected, got table)\n"
        )
        self.assertEqual(self.run_case(body=remote_lua_eof), [])
        self.assertEqual(self.run_case(body=remote_lua_eof + "[00:05:13]: next tick\n"), [])

        # Also cover "Remote execute:" prefix + command text containing ".lua:1:"
        remote_prefix = (
            '[00:05:14]: Remote execute: print("foo.lua:1: test")\n'
            '[00:05:14]: [string "../mods/workshop-3193922031/postinit/sim.lua"]:175: '
            "bad argument #3 to '_FindEntities' (number expected, got table)\n"
        )
        self.assertEqual(self.run_case(body=remote_prefix), [])

        # 1c. Local client inline console typos (STARVEJIT-8Z / 8B / 7S) with NO
        #     traceback -> suppressed BOTH at EOF and followed by a stamped line.
        local_eof = '[00:12:34]: [string "DMJ_State()"]:1: variable \'DMJ_State\' is not declared\n'
        self.assertEqual(self.run_case(body=local_eof), [])
        local_multi = (
            '[00:12:35]: [string "c_select()：Remove()"]:1: variable \'：Remove\' is not declared\n'
            '[00:12:36]: [string "·print(ThePlayer)"]:1: variable \'·print\' is not declared\n'
            "[00:12:37]: ordinary diagnostic line\n"
        )
        self.assertEqual(self.run_case(body=local_multi), [])

        # 2a. Negative: real load-time .lua syntax error (NO traceback) MUST report
        #     (including full mod path, bare .lua filename, and truncated path with /).
        load_err = '[00:00:05]: [string "../mods/workshop-123/modmain.lua"]:1: unexpected symbol near \'=\'\n'
        e_load, _ = self.single("LuaError", body=load_err)
        ex_load = e_load["exception"]["values"][0]
        self.assertEqual(ex_load["value"], "unexpected symbol near '='")
        self.assertEqual(ex_load["stacktrace"]["frames"][-1]["filename"], "../mods/workshop-123/modmain.lua")

        bare_lua_err = '[00:00:05]: [string "modmain.lua"]:1: unexpected symbol near \'=\'\n[00:00:06]: next\n'
        e_bare, _ = self.single("LuaError", body=bare_lua_err)
        self.assertEqual(e_bare["exception"]["values"][0]["stacktrace"]["frames"][-1]["filename"], "modmain.lua")

        trunc_path_err = (
            '[00:00:05]: [string "../mods/workshop-123/scripts/very_long_file_..."]:1: unexpected symbol\n'
        )
        e_trunc, _ = self.single("LuaError", body=trunc_path_err)
        self.assertEqual(e_trunc["exception"]["values"][0]["value"], "unexpected symbol")

        # 2b. Negative: real crash WITH "LUA ERROR stack traceback:" on the EXACT
        #     SAME timestamp as ReceiveRemoteExecute MUST STILL REPORT!
        remote_with_tb = (
            '[00:08:21]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute(c_spawn("broken_prefab"))\n'
            '[00:08:21]: [string "../mods/workshop-123/prefabs/broken.lua"]:42: '
            "attempt to index field 'foo' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "../mods/workshop-123/prefabs/broken.lua:42 in (local) fn (Lua) <30-50>\n"
        )
        e_tb, _ = self.single("LuaError", body=remote_with_tb)
        ex_tb = e_tb["exception"]["values"][0]
        self.assertEqual(ex_tb["value"], "attempt to index field 'foo' (a nil value)")
        self.assertEqual(ex_tb["stacktrace"]["frames"][-1]["filename"], "../mods/workshop-123/prefabs/broken.lua")

        # Inline [string "..."]:1 WITH a stack traceback MUST ALSO STILL REPORT!
        inline_with_tb = (
            '[00:08:21]: [string "DMJ_State()"]:1: variable \'DMJ_State\' is not declared\n'
            "LUA ERROR stack traceback:\n"
            '[string "DMJ_State()"]:1 in main chunk\n'
            "../mods/workshop-123/modmain.lua:50 in (local) eval (Lua) <45-55>\n"
        )
        e_in_tb, _ = self.single("LuaError", body=inline_with_tb)
        self.assertEqual(e_in_tb["exception"]["values"][0]["value"], "variable 'DMJ_State' is not declared")

        # 2c. Negative: real .lua error on a DIFFERENT timestamp after
        #     ReceiveRemoteExecute MUST STILL REPORT!
        diff_stamp = (
            '[00:08:21]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute(print("ok"))\n'
            '[00:08:22]: [string "../mods/workshop-3193922031/postinit/sim.lua"]:175: '
            "bad argument #3 to '_FindEntities' (number expected, got table)\n"
        )
        e_diff, _ = self.single("LuaError", body=diff_stamp)
        ex_diff = e_diff["exception"]["values"][0]
        self.assertEqual(ex_diff["value"], "bad argument #3 to '_FindEntities' (number expected, got table)")
        self.assertEqual(ex_diff["stacktrace"]["frames"][-1]["filename"], "../mods/workshop-3193922031/postinit/sim.lua")

        # 2d. B01: An unstamped header following ReceiveRemoteExecute MUST NOT inherit
        #     the stale remote-exec timestamp and MUST still report.
        unstamped_after_remote = (
            '[00:08:21]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute(print("ok"))\n'
            "[00:08:21]: MOD ERROR: mymod: Error loading mod!\n"
            '[string "../mods/mymod/modmain.lua"]:10: real unstamped load error\n'
        )
        e_unst, _ = self.single("LuaError", body=unstamped_after_remote)
        self.assertEqual(e_unst["exception"]["values"][0]["value"], "real unstamped load error")

        # 2e. B01: Crash-logger wrapped headers (ERROR\t and Insight Text:\t) MUST bypass
        #     Rule A / Rule B console suppression.
        wrapped_remote = (
            '[00:08:21]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute(print("ok"))\n'
            '[00:08:21]: ERROR\t[string "../mods/mymod/modmain.lua"]:10: wrapped remote crash\n'
        )
        e_wrap1, _ = self.single("LuaError", body=wrapped_remote)
        self.assertEqual(e_wrap1["exception"]["values"][0]["value"], "wrapped remote crash")

        wrapped_inline = (
            '[00:08:21]: [workshop-2189004162 (Insight)]:\t\tText:\t[string "expr"]:1: wrapped inline crash\n'
        )
        e_wrap2, _ = self.single("LuaError", body=wrapped_inline)
        self.assertEqual(e_wrap2["exception"]["values"][0]["value"], "wrapped inline crash")

        # 2f. B02: Rule A consumes last_remote_exec_stamp after ONE suppression so a
        #     second unrelated .lua error later in the same second is NOT swallowed.
        one_shot_remote = (
            '[00:08:21]: [(KU_abc12345) PlayerName] ReceiveRemoteExecute(bad())\n'
            '[00:08:21]: [string "bad()"]:1: attempt to call global \'bad\' (a nil value)\n'
            '[00:08:21]: [string "../mods/workshop-123/real.lua"]:42: real same-second mod error\n'
        )
        e_oneshot, _ = self.single("LuaError", body=one_shot_remote)
        self.assertEqual(e_oneshot["exception"]["values"][0]["value"], "real same-second mod error")
        self.assertEqual(
            e_oneshot["exception"]["values"][0]["stacktrace"]["frames"][-1]["filename"],
            "../mods/workshop-123/real.lua",
        )

        # 2g. B18: Consecutive unstamped headers (not chained via "Error in modimport")
        #     MUST commit the first header rather than silently dropping it.
        consec_unstamped = (
            '[00:09:00]: MOD ERROR: batch load\n'
            '[string "../mods/mod_a/a.lua"]:10: first unstamped error\n'
            '[string "../mods/mod_b/b.lua"]:20: second unstamped error\n'
        )
        ev_consec = self.run_case(body=consec_unstamped)
        self.assertEqual(len(ev_consec), 2)
        self.assertEqual(
            [ev["exception"]["values"][0]["value"] for ev, _ in ev_consec],
            ["first unstamped error", "second unstamped error"],
        )

        # 2h. 2B-08: Wrapped outer Error in modimport header chained to an inline
        #     [string "bootstrap"]:1 inner error (no traceback) MUST preserve
        #     header_wrapped provenance and still report (both unstamped & stamped).
        wrapped_modimport_unstamped = (
            '[00:08:21]: ERROR\t[string "scripts/mods.lua"]:310: Error in modimport: mymod importing bootstrap!\n'
            '[string "bootstrap"]:1: attempt to index a nil value\n'
        )
        e_wmi1, _ = self.single("LuaError", body=wrapped_modimport_unstamped)
        self.assertEqual(e_wmi1["exception"]["values"][0]["value"], "attempt to index a nil value")

        wrapped_modimport_stamped = (
            '[00:08:21]: ERROR\t[string "scripts/mods.lua"]:310: Error in modimport: mymod importing bootstrap!\n'
            '[00:08:21]: [string "bootstrap"]:1: stamped nested modimport failure\n'
        )
        e_wmi2, _ = self.single("LuaError", body=wrapped_modimport_stamped)
        self.assertEqual(e_wmi2["exception"]["values"][0]["value"], "stamped nested modimport failure")

        # 2i. 2B-09: Genuine Lua error quoting [(KU_abc) Player] ReceiveRemoteExecute(...)
        #     inside the error message MUST NOT be swallowed as a remote-exec banner.
        quoted_remote_str = (
            '[00:08:21]: [string "../mods/workshop-123/modmain.lua"]:42: '
            'failed on [(KU_abc12345) PlayerName] ReceiveRemoteExecute(foo())\n'
        )
        e_qr1, _ = self.single("LuaError", body=quoted_remote_str)
        self.assertEqual(
            e_qr1["exception"]["values"][0]["value"],
            "failed on [(KU_abc12345) PlayerName] ReceiveRemoteExecute(foo())",
        )

        quoted_remote_path = (
            '[00:08:21]: scripts/networkclientrpc.lua:99: '
            'unexpected [(KU_abc12345) PlayerName] ReceiveRemoteExecute(bar())\n'
        )
        e_qr2, _ = self.single("LuaError", body=quoted_remote_path)
        self.assertEqual(
            e_qr2["exception"]["values"][0]["value"],
            "unexpected [(KU_abc12345) PlayerName] ReceiveRemoteExecute(bar())",
        )

    def test_plain_debug_traceback_and_unstamped_header_in_collecting(self):
        # P1-3: Ordinary print(debug.traceback()) with 8 Lua 5.1 stack frames
        # MUST produce 0 LuaErrors (never spam Sentry or burn quota).
        diag_tb = (
            "[00:01:20]: stack traceback:\n"
            "\tscripts/foo.lua:42: in function 'update'\n"
            '\t[string "../mods/mod_a/main.lua"]:18: in function \'tick\'\n'
            "\t[C]: in function 'xpcall'\n"
            "\t(tail call): ?\n"
            "\tscripts/bar.lua:99: in function <scripts/bar.lua:80>\n"
            "\tscripts/baz.lua:12: in ?\n"
            "\tscripts/util.lua:50: in (local) helper (Lua)\n"
            "\tscripts/main.lua:10: in main chunk\n"
        )
        self.assertEqual(self.run_case(body=diag_tb), [])

        # Diagnostic print(debug.traceback("note")) and stamped per-line frames -> 0 LuaErrors.
        diag_note_tb = (
            "[00:01:20]: diagnostic trace note\n"
            "stack traceback:\n"
            "\tscripts/foo.lua:42: in function 'update'\n"
            "\tscripts/main.lua:10: in main chunk\n"
            "[00:01:21]: stack traceback:\n"
            "[00:01:21]: \tscripts/foo.lua:42: in function 'update'\n"
            "[00:01:21]: scripts/main.lua:10: in main chunk\n"
        )
        self.assertEqual(self.run_case(body=diag_note_tb), [])

        # Genuine error header followed by plain "stack traceback:" -> 1 LuaError with full traceback.
        real_plain_tb = (
            '[00:01:22]: [string "../mods/mymod/modmain.lua"]:42: attempt to index a nil value\n'
            "stack traceback:\n"
            "\t../mods/mymod/modmain.lua:42: in function 'broken'\n"
            "\t[C]: in function 'xpcall'\n"
            "\tscripts/main.lua:10: in main chunk\n"
        )
        e_real, _ = self.single("LuaError", body=real_plain_tb)
        ex_real = e_real["exception"]["values"][0]
        self.assertEqual(ex_real["value"], "attempt to index a nil value")
        frames_real = [f["filename"] for f in ex_real["stacktrace"]["frames"]]
        self.assertEqual(frames_real, ["scripts/main.lua", "[C]", "../mods/mymod/modmain.lua"])
        self.assertEqual(ex_real["stacktrace"]["frames"][-1]["function"], "broken")

        # P2-9: A genuine non-indented unstamped error header arriving right after
        # traceback frames while collecting MUST commit the prior trace and capture the new error.
        back_to_back = (
            '[00:02:00]: [string "../mods/mod_a/a.lua"]:10: first trace error\n'
            "LUA ERROR stack traceback:\n"
            "../mods/mod_a/a.lua:10 in (local) fn_a (Lua) <8-14>\n"
            '[string "../mods/mod_b/b.lua"]:20: second unstamped error\n'
            "LUA ERROR stack traceback:\n"
            "../mods/mod_b/b.lua:20 in (local) fn_b (Lua) <18-24>\n"
        )
        ev_b2b = self.run_case(body=back_to_back)
        self.assertEqual(len(ev_b2b), 2)
        self.assertEqual(
            [ev["exception"]["values"][0]["value"] for ev, _ in ev_b2b],
            ["first trace error", "second unstamped error"],
        )

    def test_dev_sentry_dsn_precedence(self):
        # B11: In development mode, an explicit non-empty SENTRY_DSN MUST take
        # precedence over a staged dsn.txt alongside the reporter executable.
        staged_dir = self.cwd / "staged_dev"
        staged_dir.mkdir()
        staged_mon = staged_dir / MONITOR.name
        shutil.copy2(MONITOR, staged_mon)
        (staged_dir / "dsn.txt").write_text("https://deadbeef@example.invalid/999\n", encoding="utf8")
        e, _ = self.single("LuaError", body=LUA, monitor_bin=staged_mon)
        self.assertEqual(e["exception"]["values"][0]["value"], MSG)

        # When SENTRY_DSN is empty, fall back to dsn.txt (invalid DSN -> exit 3).
        (staged_dir / "dsn.txt").write_text("not-a-valid-dsn\n", encoding="utf8")
        saved_dsn = self.env["SENTRY_DSN"]
        self.env["SENTRY_DSN"] = ""
        try:
            self.assertEqual(self.run_case(body=LUA, expected=3, monitor_bin=staged_mon), [])
        finally:
            self.env["SENTRY_DSN"] = saved_dsn

    @unittest.skipIf(WINDOWS, "Linux signal exit decoding")
    def test_linux_signal_exit_decoding(self):
        # B16: Decode WIFSIGNALED -> 128 + WTERMSIG(status) for unexpected fatal
        # signals like SIGKILL (OOM), while keeping SIGTERM/SIGINT excluded.
        def run_signal_case(sig):
            self.http.received.clear()
            log = self.cwd / "server_log.txt"
            page = self.cwd / "telemetry.bin"
            with tempfile.TemporaryFile() as output, subprocess.Popen(
                    [FIXTURE, "hang", "server"], cwd=self.cwd, env=self.env,
                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=output) as child:
                try:
                    pid = int(child.stdout.readline().strip())
                    log.write_text(START, encoding="utf8")
                    watcher = subprocess.Popen(
                        [MONITOR, "--watch", str(pid), str(log), "server", "on", str(page)],
                        cwd=self.cwd, env=self.env, stdout=output, stderr=output,
                    )
                    try:
                        time.sleep(0.25)
                        os.kill(pid, sig)
                        # Let watcher observe zombie status before parent reaps child.
                        watcher.wait(timeout=20)
                        output.seek(0)
                        self.assertEqual(watcher.returncode, 0, output.read()[:500])
                    finally:
                        if watcher.poll() is None:
                            watcher.kill()
                        watcher.wait()
                finally:
                    if child.poll() is None:
                        child.kill()
                    child.wait()
            return [unpack(data) for _, _, data in self.http.received]

        killed = run_signal_case(signal.SIGKILL)
        self.assertEqual(len(killed), 1, [ev["tags"]["fault"] for ev, _ in killed])
        ev_kill, _ = killed[0]
        self.assertEqual(ev_kill["tags"]["fault"], "UnexpectedExit")
        self.assertEqual(ev_kill["contexts"]["dst"]["exit_code"], "0x00000089")
        self.assertEqual(ev_kill["fingerprint"], ["UnexpectedExit", "server:in-game:exit-00000089"])

        self.assertEqual(run_signal_case(signal.SIGTERM), [])

    def test_exit_minus_one_is_unexpected_exit(self):
        # STARVEJIT-50/51: external TerminateProcess(-1) (0xffffffff) with no dump
        # and no recorded native crash must classify as UnexpectedExit, NOT NativeCrash.
        self.env["SJ_TEST_EXIT_CODE"] = "0xffffffff"
        try:
            e, _ = self.single("UnexpectedExit", "exit_one", body="")
            self.assertEqual(e["contexts"]["dst"]["exit_code"], "0xffffffff")
            self.assertEqual(e["fingerprint"], ["UnexpectedExit", f"{ROLE}:in-game:exit-ffffffff"])
            self.assertNotIn("0x", e["fingerprint"][1])

            # STARVEJIT-66: Klei server startup refusal ("E_INVALID_TOKEN" /
            # "!!!! Your Server Will Not Start !!!!") followed by exit -1 must NOT
            # emit UnexpectedExit, while a real LuaError in the same log still reports.
            invalid_token = (
                "[00:00:09]: [200] Account Failed (6): \"E_INVALID_TOKEN\"\n"
                "[00:00:09]: !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!\n"
                "[00:00:09]: !!!! Your Server Will Not Start !!!!\n"
                "[00:00:09]: !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!\n"
                "[00:00:09]: No auth token could be found.\n"
            )
            self.assertEqual(self.run_case("exit_one", body=invalid_token, role="server"), [])
            events_lua = self.run_case("exit_one", body=LUA + invalid_token, role="server")
            self.assertEqual([ev["tags"]["fault"] for ev, _ in events_lua], ["LuaError"])
        finally:
            self.env.pop("SJ_TEST_EXIT_CODE", None)

    def test_teardown_exit_one_and_tabbed_load_fe(self):
        # STARVEJIT-1J: post-lua_close + auth-ticket-cancelled exit(1) must be suppressed.
        teardown = (
            "[00:05:31]: Online Server Started on port: 10999\n"
            "[00:05:40]: lua_close took 0.91 seconds\n"
            "[00:05:41]: \tLoad FE\t\n"
            "[00:05:42]: \tLoad FE: done\t\n"
            "[00:05:43]: Reset() returning\n"
            "[00:06:31]: lua_close took 0.04 seconds\n"
            "[00:06:31]: [Steam] Auth ticket cancelled\n"
        )
        self.assertEqual(self.run_case("exit_one", teardown), [])

        # STARVEJIT-2E: full-process shutdown (~ShardLuaProxy / ~NetworkLuaProxy /
        # [Shard] Stopping shard mode + lua_close) must suppress exit(1) even if
        # the process exits before "[Steam] Auth ticket cancelled".
        full_teardown_proxies = (
            "[00:05:31]: Online Server Started on port: 10999\n"
            "[00:06:24]: [Shard] Stopping shard mode\n"
            "[00:06:24]: Collecting garbage...\n"
            "[00:06:24]: lua_gc took 0.07 seconds\n"
            "[00:06:24]: ~ShardLuaProxy()\n"
            "[00:06:24]: ~NetworkLuaProxy()\n"
            "[00:06:24]: ~SimLuaProxy()\n"
            "[00:06:24]: [Workshop] CancelDownloads for all pending downloads\n"
            "[00:06:24]: lua_close took 0.07 seconds\n"
        )
        self.assertEqual(self.run_case("exit_one", full_teardown_proxies), [])

        full_teardown_shard_only = (
            "[00:05:31]: Online Server Started on port: 10999\n"
            "[00:06:24]: ~NetworkLuaProxy()\n"
            "[00:06:24]: lua_close took 0.05 seconds\n"
        )
        self.assertEqual(self.run_case("exit_one", full_teardown_shard_only), [])

        # Mid-session Reset() only logs ~SimLuaProxy() + lua_close (NO full-shutdown
        # proxy/shard marker) -> exit(1) MUST still be reported!
        mid_session_reset = (
            "[00:05:31]: Online Server Started on port: 10999\n"
            "[00:05:32]: Reset() returning\n"
            "[00:05:40]: Collecting garbage...\n"
            "[00:05:40]: ~SimLuaProxy()\n"
            "[00:05:40]: lua_close took 0.05 seconds\n"
        )
        e_reset, _ = self.single("UnexpectedExit", "exit_one", mid_session_reset)
        self.assertIn("exit-00000001", e_reset["fingerprint"][1])

        # After returning to Main Menu (\tLoad FE\t), session must be 'menu' on client,
        # and teardown_done must reset so a mid-menu exit(1) IS still reported.
        back_to_menu = (
            "[00:05:31]: Online Server Started on port: 10999\n"
            "[00:05:40]: ~ShardLuaProxy()\n"
            "[00:05:40]: lua_close took 0.91 seconds\n"
            "[00:05:40]: [Steam] Auth ticket cancelled\n"
            "[00:05:41]: \tLoad FE\t\n"
            "[00:05:42]: \tLoad FE: done\t\n"
            "[00:05:43]: Reset() returning\n"
        )
        e, _ = self.single("UnexpectedExit", "exit_one", back_to_menu)
        self.assertNotIn("0x", e["fingerprint"][1])
        self.assertIn("exit-00000001", e["fingerprint"][1])
        if WINDOWS:
            self.assertEqual(e["tags"]["session"], "menu")

    def test_server_exit_six_after_lua_error(self):
        # STARVEJIT-3H: Klei dedicated server intentionally calls exit(6) 2s after
        # DisplayError() logs a Lua error. Once LuaError was already flushed/sent,
        # exit(6) on server must NOT emit a duplicate UnexpectedExit.
        self.env["SJ_TEST_EXIT_CODE"] = "6"
        try:
            # 1. Server LuaError flushed before exit(6) -> ONLY LuaError, no UnexpectedExit.
            events = self.run_case("exit_one", body=LUA, later="", role="server")
            self.assertEqual([e["tags"]["fault"] for e, _ in events], ["LuaError"])

            # 2. Server exit(6) WITHOUT any prior LuaError -> STILL emits UnexpectedExit: 0x6.
            e_srv, _ = self.single("UnexpectedExit", "exit_one", body="", role="server")
            self.assertEqual(e_srv["contexts"]["dst"]["exit_code"], "0x00000006")
            self.assertIn("exit-00000006", e_srv["fingerprint"][1])

            # 3. Client exit(6) even after LuaError -> STILL emits both LuaError and UnexpectedExit.
            if WINDOWS:
                events_cli = self.run_case("exit_one", body=LUA, later="", role="client")
                self.assertEqual([e["tags"]["fault"] for e, _ in events_cli], ["LuaError", "UnexpectedExit"])
                self.assertEqual(events_cli[1][0]["contexts"]["dst"]["exit_code"], "0x00000006")
                self.assertIn("exit-00000006", events_cli[1][0]["fingerprint"][1])
        finally:
            self.env.pop("SJ_TEST_EXIT_CODE", None)


    def test_hang(self):
        e,files=self.single("GameHang","hang")
        self.assertGreaterEqual(e["contexts"]["dst"]["unresponsive_seconds"],1)
        if WINDOWS:
            self.assertEqual(e["tags"]["minidump"],"captured")
            self.assertTrue(files["dst.dmp"].startswith(b"MDMP"))
            # B03: Headless Windows Dedicated Server hang detection via telemetry tick heartbeat.
            e_srv, files_srv = self.single("GameHang", "hang", role="server")
            self.assertEqual(e_srv["tags"]["dst.role"], "server")
            self.assertEqual(e_srv["tags"]["minidump"], "captured")
            self.assertTrue(files_srv["dst.dmp"].startswith(b"MDMP"))
            self.assertEqual(self.run_case("paused", "[00:00:05]: Sim paused\n", role="server"), [])
            self.assertEqual(self.run_case("ticks", role="server"), [])
            self.assertEqual(self.run_case("hang", no_page=True, role="server"), [])
        else:
            self.assertIn(b"Thread ",files["linux-threads.txt"])
            self.assertIn(b"sj_report_fixture",files["linux-threads.txt"])
            self.assertEqual(self.run_case("paused","[00:00:05]: Sim paused\n"),[])
            self.assertEqual(self.run_case("ticks"),[])
            self.assertEqual(self.run_case("hang",no_page=True),[])

    def test_hang_suppressed_while_log_grows(self):
        stop = threading.Event()
        log = self.cwd / f"{ROLE}_log.txt"
        def writer():
            i = 0
            while not stop.is_set() and i < 12:
                time.sleep(0.25)
                if stop.is_set():
                    break
                with log.open("a", encoding="utf8") as handle:
                    handle.write(f"[00:00:10]: Loading mod asset {i}\n")
                i += 1
        t = threading.Thread(target=writer, daemon=True)
        def start_writer():
            t.start()
        try:
            events = self.run_case("hang", during=start_writer)
            self.assertEqual(events, [])
        finally:
            stop.set()
            if t.is_alive():
                t.join(timeout=5)

    def test_native(self):
        e,files=self.single("NativeCrash","av",LUA+LUA)
        self.assertEqual(e["extra"]["related_lua"][0]["count"],2)
        self.assertEqual(e["tags"]["crash.region"],"dst")
        if WINDOWS:
            self.assertEqual(e["tags"]["minidump"],"attached")
            self.assertEqual(files["dst.dmp"],(self.cwd/"donotstarvetogether_client.dmp").read_bytes())
            self.assertNotIn("debug_meta",e)
            self.assertIn("0xc0000005",e["message"])
            e,files=self.single("NativeCrash","nodump")
            self.assertNotIn("dst.dmp",files)
            ex=e["exception"]["values"][0]
            self.assertEqual(ex["value"],"0xc0000005")
            self.assertEqual(ex["stacktrace"]["frames"][-1]["package"].lower(),"sjreportfixture.exe")
            self.assertEqual(e["tags"]["crash.region"],"dst")
            self.assertTrue(e["debug_meta"]["images"][0]["code_id"])
            self.assertEqual(self.run_case("handled"),[])
        else:
            ex=e["exception"]["values"][0]
            self.assertEqual(ex["value"],"SIGSEGV")
            frames=ex["stacktrace"]["frames"]
            self.assertGreaterEqual(len(frames),3)
            self.assertGreaterEqual(sum(f.get("package")=="sj_report_fixture" for f in frames),3)
            self.assertEqual(frames[-1]["package"],"sj_report_fixture")
            images=e["debug_meta"]["images"]
            self.assertEqual(len({i["code_file"] for i in images}),len(images))
            self.assertTrue(next(i for i in images if i["code_file"]=="sj_report_fixture")["code_id"])
            for mode,sig in [("divide","SIGFPE"),("abort","SIGABRT"),("chain","SIGABRT")]:
                with self.subTest(mode=mode):
                    e,_=self.single("NativeCrash",mode)
                    self.assertEqual(e["exception"]["values"][0]["value"],sig)

    @unittest.skipUnless(WINDOWS,"Windows server minidumps")
    def test_shard_dumps(self):
        for shard in ("Master","Caves"):
            name=f"donotstarvetogether_{shard.lower()}.dmp"
            with self.subTest(shard=shard):
                e,files=self.single("NativeCrash",shard.lower(),role="server",shard=shard)
                self.assertEqual(e["tags"]["dst.role"],"server")
                self.assertEqual(e["tags"]["shard"],shard)
                self.assertEqual(e["tags"]["minidump"],"attached")
                self.assertEqual(files["dst.dmp"],(self.cwd/shard/name).read_bytes())
                # A new process must reject the previous shard dump, even with a fresh mtime.
                e,files=self.single("NativeCrash","nodump",role="server",shard=shard,
                                    during=lambda:os.utime(self.cwd/shard/name))
                self.assertNotIn("dst.dmp",files)

    @unittest.skipUnless(WINDOWS,"Windows server minidumps")
    def test_dump_from_log(self):
        name=self.cwd/"My Shard"/"custom shard.dmp"
        body=f"[00:00:06]: {native(name)} written\n"
        e,files=self.single("NativeCrash","named",body,role="server",shard="My Shard")
        self.assertEqual(e["tags"]["minidump"],"attached")
        self.assertEqual(files["dst.dmp"],name.read_bytes())
        body="[00:00:06]: ..\\other.dmp written\n"
        e,files=self.single("NativeCrash","outside",body,role="server",shard="Caves")
        self.assertTrue((self.cwd/"other.dmp").exists())
        self.assertNotIn("dst.dmp",files)

    def test_code_regions(self):
        for i,region in enumerate(["jit_trace_mcode","jit_mjit","jit_estub","trampoline"],1):
            if WINDOWS and i>1:continue
            with self.subTest(region=region):
                e,_=self.single("NativeCrash","jit"+str(i))
                self.assertEqual(e["tags"]["crash.region"],region)
                self.assertIn("+0x42",e["contexts"]["starvejit"]["crash_code_range"])
                if region=="trampoline":
                    self.assertIn("+0x42",e["fingerprint"][1])
                else:
                    # Dynamic JIT slabs must not embed volatile +0x<slab_offset> in fingerprint.
                    self.assertEqual(e["fingerprint"],["NativeCrash",f"{region}:{ROLE}"])
                    self.assertNotIn("+0x42",e["fingerprint"][1])

    def test_jit_slab_overflow_and_trace_grouping(self):
        # >8 MiB (>64 slabs) mcode overflow must still resolve jit_trace_mcode,
        # group by crash_trace_loc (not volatile slab offset), and tag crash.trace.
        e, files = self.single("NativeCrash", "jit_overflow")
        self.assertEqual(e["tags"]["crash.region"], "jit_trace_mcode")
        expected_loc = "scripts/jit_crash.lua:99" if WINDOWS else "../mods/workshop-2886753796/modinfo.lua:71"
        self.assertEqual(e["tags"]["crash.trace"], expected_loc)
        self.assertEqual(e["fingerprint"], ["NativeCrash", f"jit_trace_mcode:{expected_loc}"])
        self.assertEqual(e["contexts"]["starvejit"]["crash_trace"]["location"], expected_loc)
        if WINDOWS:
            self.assertEqual(e["tags"]["minidump"], "captured")
            self.assertTrue(files["dst.dmp"].startswith(b"MDMP"))
            self.assertIn("+0x", e["contexts"]["starvejit"]["crash_code_range"])

    @unittest.skipUnless(WINDOWS,"Windows dump handling")
    def test_own_dump_priority_and_limits(self):
        e,files=self.single("DSTAssertion","av",LUA+ASSERT)
        self.assertTrue(files["dst.dmp"])
        self.assertEqual(e["contexts"]["dst"]["assertion"],EXPR)
        self.assertEqual(e["tags"]["assertion.site"],"asyncfilesexist.cpp:54")
        self.assertEqual(e["message"],"DSTAssertion: asyncfilesexist.cpp:54")
        self.assertNotIn(EXPR,e["message"])
        self.assertEqual(len(e["extra"]["related_lua"]),1)
        e,files=self.single("DSTAssertion","assert",ASSERT)
        self.assertEqual(e["tags"]["minidump"],"captured")
        self.assertTrue(files["dst.dmp"].startswith(b"MDMP"))
        for mode,status in (("large","too-large"),("full","incomplete")):
            with self.subTest(mode=mode):
                e,files=self.single("NativeCrash",mode)
                self.assertNotIn("dst.dmp",files)
                self.assertEqual(e["tags"]["minidump"],status)
                self.assertTrue(e["exception"]["values"][0]["stacktrace"]["frames"])
                self.assertEqual(e["debug_meta"]["images"][0]["code_file"].lower(),"sjreportfixture.exe")
        self.assertEqual(self.run_case(during=lambda:os.utime(self.cwd/"donotstarvetogether_client.dmp")),[])

    @unittest.skipUnless(WINDOWS, "Windows pre-exit dump wait")
    def test_win64_dump_written_waits_for_exit(self):
        # P1-4: When ".dmp written" is logged while the crashing process stays alive
        # past the grace window before flushing/exiting, the reporter MUST wait for
        # exit instead of prematurely emitting a bare "DST crash dump" event.
        marker = "[00:00:06]: donotstarvetogether_client.dmp written\n"
        e_dmp, files_dmp = self.single("NativeCrash", "av", body=marker, later="")
        self.assertEqual(e_dmp["tags"]["minidump"], "attached")
        self.assertEqual(files_dmp["dst.dmp"], (self.cwd / "donotstarvetogether_client.dmp").read_bytes())
        self.assertIn("0xc0000005", e_dmp["message"])

        e_veh, files_veh = self.single("NativeCrash", "nodump", body=marker, later="")
        self.assertNotIn("dst.dmp", files_veh)
        ex_veh = e_veh["exception"]["values"][0]
        self.assertEqual(ex_veh["value"], "0xc0000005")
        self.assertEqual(ex_veh["stacktrace"]["frames"][-1]["package"].lower(), "sjreportfixture.exe")

    @unittest.skipUnless(WINDOWS,"Windows crash telemetry and proxy scan")
    def test_win64_crash_telemetry_and_jit_live_dump(self):
        e, files = self.single("NativeCrash", "nodump")
        sj = e["contexts"]["starvejit"]
        self.assertEqual(sj["crash_fault_addr"], "0x0")
        self.assertEqual(sj["crash_access_type"], "write")
        self.assertIn("crash_regs", sj)
        for reg in ("rax", "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r15", "rsp", "rbp", "rip"):
            self.assertIn(reg, sj["crash_regs"])
        self.assertTrue(sj.get("crash_mcode"))
        self.assertLessEqual(sj["crash_mcode_offset"], 0)

        e, files = self.single("NativeCrash", "jit_live")
        self.assertEqual(e["tags"]["minidump"], "captured")
        self.assertTrue(files["dst.dmp"].startswith(b"MDMP"))
        self.assertEqual(e["tags"]["crash.region"], "jit_trace_mcode")
        self.assertEqual(e["tags"]["crash.trace"], "scripts/jit_crash.lua:99")
        self.assertEqual(e["fingerprint"], ["NativeCrash", "jit_trace_mcode:scripts/jit_crash.lua:99"])
        sj = e["contexts"]["starvejit"]
        self.assertEqual(sj["crash_fault_addr"], "0x1234")
        self.assertEqual(sj["crash_access_type"], "read")
        self.assertEqual(sj["crash_regs"]["rax"], "0x1234")
        self.assertIn("8b 00", sj["crash_mcode"])
        self.assertEqual(sj["crash_trace"], {"number": 77, "location": "scripts/jit_crash.lua:99"})

    @unittest.skipUnless(WINDOWS,"Windows non-hex fingerprints and nested VEH")
    def test_win64_non_hex_fingerprints_and_nested_veh(self):
        # STARVEJIT-16: no-dump exit codes must use non-0x symbolic tokens so Sentry
        # never scrubs them to "<hex>", and 0xcfffffff must classify as GameHang.
        e1, _ = self.single("NativeCrash", "exit_0409")
        self.assertEqual(e1["fingerprint"], ["NativeCrash", "client:STATUS_STACK_BUFFER_OVERRUN"])
        self.assertNotIn("0x", e1["fingerprint"][1])

        e2, _ = self.single("NativeCrash", "exit_0005")
        self.assertEqual(e2["fingerprint"], ["NativeCrash", "client:STATUS_ACCESS_VIOLATION"])
        self.assertNotEqual(e1["fingerprint"], e2["fingerprint"])

        e3, _ = self.single("GameHang", "exit_hang")
        self.assertEqual(e3["fingerprint"], ["GameHang", "client:STATUS_APPLICATION_HANG"])
        self.assertEqual(e3["level"], "error")

        # Nested/secondary VEH exception must NOT overwrite the first recorded fault.
        e4, _ = self.single("NativeCrash", "nested_veh")
        sj = e4["contexts"]["starvejit"]
        self.assertEqual(sj["crash_rip"], "0x11000042")
        self.assertEqual(sj["crash_fault_addr"], "0xdead")
        self.assertEqual(sj["crash_access_type"], "read")
        self.assertEqual(sj["crash_regs"]["rax"], "0x1111")

    @unittest.skipUnless(WINDOWS,"Windows third-party proxy DLL detection")
    def test_third_party_dll_detection(self):
        local_bin = self.cwd / "bin64"
        local_bin.mkdir()
        local_fix = local_bin / "SJReportFixture.exe"
        shutil.copy2(FIXTURE, local_fix)
        # Unloaded proxy DLLs sitting in bin64/ MUST NOT be blamed (STARVEJIT-2N).
        (local_bin / "dinput8.dll").write_bytes(b"")
        (local_bin / "winmm.dll").write_bytes(b"")
        self.env["SJ_TEST_PROXY_DLL"] = "dbghelp.dll"
        e_unloaded, _ = self.single("LuaError", body=LUA, fixture_bin=local_fix)
        self.assertNotIn("third_party_dlls", e_unloaded["tags"])
        self.assertNotIn("third_party_dlls", e_unloaded["contexts"]["dst"])

        # A proxy DLL actually loaded from bin64/ MUST be detected while unloaded
        # siblings (dinput8.dll / winmm.dll) remain excluded.
        sys_root = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
        sys_dbghelp = sys_root / "dbghelp.dll"
        if sys_dbghelp.exists():
            shutil.copy2(sys_dbghelp, local_bin / "dbghelp.dll")
            e_loaded, _ = self.single("LuaError", body=LUA, fixture_bin=local_fix)
            self.assertEqual(e_loaded["tags"]["third_party_dlls"], "dbghelp.dll")
            self.assertEqual(e_loaded["contexts"]["dst"]["third_party_dlls"], "dbghelp.dll")

        # Co-loaded DontStarveLuaJIT2 DLLs (e.g. Injector.dll loaded from a workshop
        # mod directory outside bin64/) MUST also surface in third_party_dlls.
        sys_version = sys_root / "version.dll"
        if sys_version.exists():
            mod_dir = self.cwd / "workshop-3444078585"
            mod_dir.mkdir()
            injected = mod_dir / "Injector.dll"
            shutil.copy2(sys_version, injected)
            self.env["SJ_TEST_LOAD_DLL"] = str(injected)
            try:
                e_inj, _ = self.single("LuaError", body=LUA, fixture_bin=local_fix)
                expected = "dbghelp.dll,Injector.dll" if sys_dbghelp.exists() else "Injector.dll"
                self.assertEqual(e_inj["tags"]["third_party_dlls"], expected)
                self.assertEqual(e_inj["contexts"]["dst"]["third_party_dlls"], expected)
            finally:
                self.env.pop("SJ_TEST_LOAD_DLL", None)

    def test_panic_and_exit(self):
        e,_=self.single("UnexpectedExit","startup_cold",prefix="")
        self.assertEqual(e["tags"]["log_attached"],"false")
        self.assertEqual(e["contexts"]["dst"]["exit_code"],"0x0000002a")
        self.assertEqual(e["exception"]["values"][0]["value"],"At startup 0x0000002a")
        e,_=self.single("UnexpectedExit","startup",prefix="")
        self.assertEqual(e["tags"]["log_attached"],"false")
        self.assertEqual(e["exception"]["values"][0]["value"],"In game 0x0000002a")
        self.assertEqual(self.run_case("startup","[00:00:04]: Shutting down\n"),[])
        self.assertEqual(self.run_case("startup","[00:00:04]: Parent process is dead, exiting...\n"),[])
        e,_=self.single("LuaError","panic",LUA)
        self.assertEqual(e["contexts"]["starvejit"]["panic_msg"],"unprotected Lua call")
        e,files=self.single("LuaError",body=LUA,no_page=True)
        self.assertNotIn("starvejit.log",files)
        self.assertNotIn("jit_flags",e["contexts"]["starvejit"])

    def test_retry(self):
        for code in (None,408,429,503):
            with self.subTest(code=code):
                self.http.code=code
                self.single("LuaError",body=LUA)
                self.http.code=200
                cached,=self.cache.glob("*.envelope")
                wire=cached.read_bytes()
                self.assertEqual(self.run_case(enabled="off"),[])
                self.assertTrue(cached.exists())
                self.single("LuaError")
                self.assertEqual(self.http.received[0][2],wire)
                self.assertFalse(cached.exists())
        self.http.code=403
        self.single("LuaError",body=LUA)
        self.assertFalse(list(self.cache.glob("*.envelope")))

    def test_slow_retry_does_not_hide_hang(self):
        self.http.code=503
        self.single("LuaError",body=LUA)
        self.http.code=200
        self.http.delay=2.5
        events=self.run_case("hang")
        self.assertEqual([e["tags"]["fault"] for e,_ in events],["LuaError","GameHang"])
        self.assertFalse(list(self.cache.glob("*.envelope")))

    def test_parallel_cache_writers(self):
        self.cache.mkdir(parents=True)
        self.http.received.clear()
        self.http.code=503
        with ThreadPoolExecutor(max_workers=2) as pool:
            lock = None
            if not WINDOWS:
                import fcntl
                lock=(self.cache/".lock").open("wb")
                fcntl.flock(lock,fcntl.LOCK_EX)
            try:
                jobs=[pool.submit(self.run_case,body=LUA,role="server",shard=shard,parallel=True)
                      for shard in ("Master","Caves")]
                if lock:
                    deadline=time.monotonic()+6
                    while len(self.http.received)<2 and time.monotonic()<deadline:
                        time.sleep(.02)
                    self.assertEqual(len(self.http.received),2)
                    time.sleep(.1)
                    self.assertEqual(list(self.cache.glob("*.envelope")),[])
            finally:
                if lock:
                    lock.close()
            for job in jobs:
                job.result(timeout=15)
        saved=[unpack(p.read_bytes())[0] for p in self.cache.glob("*.envelope")]
        self.assertCountEqual([e["tags"]["shard"] for e in saved],["Master","Caves"])
        # On recovery both observers start together. Only one may replay each envelope.
        self.http.received.clear()
        self.http.code=200
        self.http.delay=.4
        with ThreadPoolExecutor(max_workers=2) as pool:
            jobs=[pool.submit(self.run_case,role="server",shard=shard,parallel=True)
                  for shard in ("Master","Caves")]
            for job in jobs:
                job.result(timeout=15)
        replayed=[unpack(wire)[0]["event_id"] for _,_,wire in self.http.received]
        self.assertCountEqual(replayed,[e["event_id"] for e in saved])
        self.assertFalse(list(self.cache.glob("*.envelope")))

    def test_cache_limits(self):
        self.cache.mkdir(parents=True)
        for i in range(23):
            (self.cache/f"{i:03}_file.envelope").write_bytes(b"{}")
        expired=self.cache/"zzz_old.envelope"
        expired.write_bytes(b"{}")
        os.utime(expired,(1,1))
        self.assertEqual(self.run_case(),[])
        self.assertFalse(expired.exists())
        self.assertEqual(len(list(self.cache.glob("*.envelope"))),20)
        for i in range(3):
            with (self.cache/f"yyy_{i}.envelope").open("wb") as f:
                f.truncate(12*1024*1024)
        self.http.code=500
        self.single("LuaError",body=LUA)
        self.assertLessEqual(sum(p.stat().st_size for p in self.cache.glob("*.envelope")),32*1024*1024)

    def test_long_messages_locals_and_mod_limit(self):
        mods="".join(f"[00:00:02]: Loading mod: local_{i} (Name {i}) Version:1\n" for i in range(525))
        long="long"+"x"*64000
        e,_=self.single("LuaError",body=mods+LUA.replace(MSG,long).replace("x = 42","x = "+long))
        self.assertEqual(e["contexts"]["dst"]["mod_count"],512)
        self.assertEqual(len(e["extra"]["mods"]),512)
        ex=e["exception"]["values"][0]
        self.assertEqual(ex["value"],long)
        self.assertEqual(ex["stacktrace"]["frames"][-1]["vars"]["x"],long)

    def test_invalid_endpoint(self):
        self.env["SENTRY_ENVIRONMENT"]="production"
        self.assertEqual(self.run_case(body=LUA,expected=3),[])
        self.env["SENTRY_ENVIRONMENT"]="development"
        self.env["SENTRY_DSN"]="http://abc@example.invalid:80/1"
        self.assertEqual(self.run_case(body=LUA,expected=3),[])

    @unittest.skipIf(WINDOWS,"Linux socket transport")
    def test_loopback_fallback(self):
        self.env["SJ_TEST_SOCKET"]="1"
        self.single("LuaError",body=LUA)


if __name__=="__main__":
    unittest.main(verbosity=2)
