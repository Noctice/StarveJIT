"""Integration tests for SJ_REPORTER_TESTS builds. All faults use disposable processes.
On Linux set SJ_REPORTER_TEST_BIN to the CMake output and SJ_REPORTER_WINE=1
for the cross-compiled suite. On Windows the default is RelWithDebInfo.
"""
from concurrent.futures import ThreadPoolExecutor
import http.server
import json
import os
from pathlib import Path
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
[00:00:00]: Loading mod: workshop-3853257361 (StarveJIT) Version:1.1.2
[00:00:01]: Loading mod: workshop-1234567890 (Name @ α) Version:1.2.3
[00:00:01]: [StarveJIT] Active: StarveJIT 1.1.2 (Windows/x64, JIT=ON, DST build=765779, companion=1.1.2)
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
        script = (ROOT / "dst/starvejit-dst-win64-diagnose.bat").read_bytes()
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
        args = ["cmd.exe", "/d", "/c", r"dst\starvejit-dst-win64-diagnose.bat", root,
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
        self.assertEqual(event["contexts"]["versions"]["starvejit_log_companion"], "1.1.2")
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
                 coarse=False):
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
                [*PREFIX, FIXTURE, mode, role], cwd=work, env=env, stdin=subprocess.PIPE,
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
                cmd = [*PREFIX, MONITOR, "--watch", str(pid), native(log), role, "on"]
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
        self.assertEqual(tags["companion"],"1.1.2")
        self.assertEqual(tags["dst.platform"],"proton" if WINE else "windows" if WINDOWS else "linux")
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


    def test_hang(self):
        e,files=self.single("GameHang","hang")
        self.assertGreaterEqual(e["contexts"]["dst"]["unresponsive_seconds"],1)
        if WINDOWS:
            self.assertEqual(e["tags"]["minidump"],"captured")
            self.assertTrue(files["dst.dmp"].startswith(b"MDMP"))
        else:
            self.assertIn(b"Thread ",files["linux-threads.txt"])
            self.assertIn(b"sj_report_fixture",files["linux-threads.txt"])
            self.assertEqual(self.run_case("paused","[00:00:05]: Sim paused\n"),[])
            self.assertEqual(self.run_case("ticks"),[])
            self.assertEqual(self.run_case("hang",no_page=True),[])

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
                self.assertIn("+0x42",e["fingerprint"][1])

    @unittest.skipUnless(WINDOWS,"Windows dump handling")
    def test_own_dump_priority_and_limits(self):
        e,files=self.single("DSTAssertion","av",LUA+ASSERT)
        self.assertTrue(files["dst.dmp"])
        self.assertEqual(e["contexts"]["dst"]["assertion"],EXPR)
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

    def test_panic_and_exit(self):
        e,_=self.single("UnexpectedExit","startup",prefix="")
        self.assertEqual(e["contexts"]["dst"]["exit_code"],"0x0000002a")
        self.assertEqual(self.run_case("startup","[00:00:04]: Shutting down\n"),[])
        e,_=self.single("LuaError","panic",LUA)
        self.assertEqual(e["contexts"]["starvejit"]["panic_msg"],"unprotected Lua call")
        e,files=self.single("LuaError",body=LUA,no_page=True)
        self.assertNotIn("starvejit.log",files)
        self.assertNotIn("jit_flags",e["contexts"]["starvejit"])

    def test_retry(self):
        for code in (None,429,503):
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
