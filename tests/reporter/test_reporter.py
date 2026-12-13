"""Run from the repository root after building with SJ_REPORTER_TESTS=ON.
All traffic goes to a loopback Sentry envelope receiver. No account required.
"""
import http.server
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import time
import unittest

BIN = Path(__file__).resolve().parents[2] / "build/reporter-tests/RelWithDebInfo"
START = """[00:00:00]: Version: 765779
[00:00:00]: Steam AppBuildID: 27075228
[00:00:00]: Loading mod: workshop-2130351510 (Auto Refuel) Version:25-6-24
[00:00:00]: Loading mod: InventoryLocal (Local) Version:1.3.0
[00:00:00]: Loading mod: workshop-3853257361 (StarveJIT) Version:1.1.2
[00:00:01]: Loading mod: workshop-1234567890 (SECRET_MOD_NAME) Version:1.2.3
[00:00:01]: [StarveJIT] Active: StarveJIT 1.1.2 (Windows/x64, JIT=ON, DST build=765779, companion=1.1.2)
[00:00:01]: [Say] SECRET_CHAT STEAM_76561199999999999
[00:00:01]: connecting to 192.0.2.47 SECRET_TOKEN
[00:00:02]: Reset() returning
"""
LUA = """[00:00:04]: [string "../mods/workshop-1234567890/modmain.lua"]:42: attempt to index local 'SECRET_VALUE'
LUA ERROR stack traceback:
../mods/workshop-1234567890/modmain.lua:42 in (local) SECRET_FUNC (Lua)
    x = SECRET_DATA
scripts/update.lua:123 in () ? (Lua)
"""
ASSERT = r"""[00:00:06]: Assert failure 'SECRET_USERNAME' at ..\source\simlib\asyncfilesexist.cpp(54): Trace follows...
[00:00:06]: C:\Users\SECRET_USER\donotstarvetogether_client.dmp written.
"""


def items(envelope):
    for meta, data in unpack(envelope):
        yield meta["type"], data


class Sink(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        data = self.rfile.read(int(self.headers['content-length']))
        if self.server.code is None:
            self.close_connection = True
            return
        self.server.received.append(data)
        self.send_response(self.server.code)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"{}")

    def log_message(self, *args):
        pass


def unpack(envelope):
    _, _, rest = envelope.partition(b'\n')
    while rest:
        header, _, rest = rest.partition(b'\n')
        meta = json.loads(header)
        n = meta["length"]
        yield meta, rest[:n]
        rest = rest[n:].lstrip(b'\n')


@unittest.skipUnless(os.name == "nt", "Windows reporter")
class TestReporter(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.http = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Sink)
        cls.http.received = []
        cls.http.code = 200
        threading.Thread(target=cls.http.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls):
        cls.http.shutdown()
        cls.http.server_close()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.cwd = Path(self.tmp.name)

    def run_case(self, mode, body="", enabled=True, role="client", stale=False, detailed=False, later=None):
        self.http.received.clear()
        env = dict(os.environ, LOCALAPPDATA=str(self.cwd),
                   STARVEJIT_REPORTS="1" if enabled else "0",
                   STARVEJIT_REPORT_DUMPS="1" if detailed else "0",
                   SENTRY_DSN=f"http://abc@127.0.0.1:{self.http.server_port}/1",
                   SENTRY_ENVIRONMENT="development")
        log = self.cwd / f"{role}_log.txt"
        if stale:
            log.write_text(START + body)
            os.utime(log, (1, 1))
        with subprocess.Popen([BIN / "SJReportFixture.exe", mode], cwd=self.cwd,
                              env=env, stdin=subprocess.PIPE) as child:
            try:
                if not stale:
                    log.write_text(START + body if mode != "startup" else "")
                watcher = subprocess.Popen(
                    [BIN / "StarveJITReporter.exe", "--watch", str(child.pid), log, role, "on"],
                    env=env, cwd=self.cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                with watcher:
                    time.sleep(.6)
                    if later:
                        time.sleep(1)
                        with log.open("a") as handle:
                            handle.write(later)
                        time.sleep(.2)
                    child.communicate(b"x", timeout=6)
                    stdout, _ = watcher.communicate(timeout=15)
                    self.assertEqual(watcher.returncode, 0, stdout[:400])
            finally:
                if child.poll() is None:
                    child.kill()
        self.envelopes = [list(unpack(data)) for data in self.http.received]
        self.dumps = [data for batch in self.envelopes for header, data in batch
                      if header.get("attachment_type") == "event.minidump"]
        if not detailed:
            self.assertFalse(self.dumps)
        raw = b"".join(data for batch in self.envelopes for header, data in batch
                       if header.get("attachment_type") != "event.minidump")
        for forbidden in (b"SECRET_", b"76561199999999999", b"192.0.2.47", b"MDMP",
                          b"\\\\Users\\\\", b"StarveJITReporter.exe"):
            self.assertNotIn(forbidden, raw, f"Privacy leak: {forbidden!r}")
        return [(typ, data) for envelope in self.http.received for typ, data in items(envelope)]

    def assert_event(self, reports, name):
        events = [json.loads(data) for kind, data in reports if kind == "event"]
        self.assertEqual(len(events), 1)
        event = events[0]
        self.assertEqual(event["tags"]["fault"], name)
        self.assertEqual(event["environment"], "development")
        self.assertTrue(event["release"].startswith("starvejit@"))
        self.assertTrue(event["extra"]["hardware"]["ram_mib"] > 0)
        if name != "UnexpectedExit":
            self.assertIn("attachment", dict(reports))
        return event

    def test_clean_exit_stale_log_and_disabled(self):
        self.assertEqual(self.run_case("clean"), [])
        self.assertEqual(self.run_case("clean", LUA, stale=True), [])
        self.assertEqual(self.run_case("nodump", ASSERT, enabled=False), [])

    def test_lua_error_duplicate_and_privacy(self):
        reports = self.run_case("lua", LUA + LUA, role="server")
        event = self.assert_event(reports, "LuaError")
        self.assertEqual(event["tags"]["dst.role"], "server")
        self.assertEqual(event["tags"]["dst.build"], "765779")
        self.assertEqual(event["tags"]["steam.build"], "27075228")
        self.assertEqual(event["tags"]["companion"], "1.1.2")
        self.assertEqual(event["extra"]["traceback_count"], 2)
        mods = event["extra"]["mods"]
        self.assertEqual(mods["workshop-1234567890"], {"version": "1.2.3"})
        self.assertEqual(mods["workshop-2130351510"], {"name": "Auto Refuel", "version": "25-6-24"})
        self.assertEqual(mods["InventoryLocal"]["version"], "1.3.0")
        self.assertNotIn("workshop-3853257361", mods)
        ex = event["exception"]["values"][0]
        self.assertIn("attempt to index", ex["value"])
        self.assertEqual([x["lineno"] for x in ex["stacktrace"]["frames"]], [123, 42])
        self.assertNotIn(b"modmain.lua", dict(reports)["attachment"])
        self.assertIn("transaction", dict(reports))
        self.assertIn("log", dict(reports))

    def test_assertion_takes_priority_over_dump(self):
        event = self.assert_event(self.run_case("clean", ASSERT), "DSTAssertion")
        self.assertIn("asyncfilesexist.cpp:54", str(event["exception"]))

    def test_native_exceptions(self):
        for mode, code in (("av", "0xc0000005"), ("divide", "0xc0000094"), ("nodump", "0xc0000005")):
            with self.subTest(mode=mode):
                if mode == "nodump":
                    (self.cwd / "donotstarvetogether_client.dmp").write_bytes(b"MDMP")
                event = self.assert_event(self.run_case(mode), "NativeCrash")
                self.assertIn(code, str(event["exception"]))
                if mode == "av":
                    self.assertEqual(event["debug_meta"]["images"][0]["code_file"], "SJReportFixture.exe")
                    self.assertIn("instruction_addr", str(event["exception"]))
                if mode != "nodump":
                    self.assertTrue((self.cwd / "donotstarvetogether_client.dmp").is_file())

    def test_startup_failure(self):
        self.assert_event(self.run_case("startup"), "UnexpectedExit")

    def test_hang(self):
        self.assert_event(self.run_case("hang"), "GameHang")

    def test_detailed_attaches_one_dump_and_one_event(self):
        reports = self.run_case("av", LUA + LUA, detailed=True)
        event = self.assert_event(reports, "NativeCrash")
        self.assertNotIn("exception", event)
        self.assertEqual(event["tags"]["minidump"], "attached")
        self.assertEqual(event["extra"]["related_lua"][0]["count"], 2)
        self.assertEqual(self.dumps, [(self.cwd / "donotstarvetogether_client.dmp").read_bytes()])
        batches = [batch for batch in self.envelopes if any(h.get("attachment_type") == "event.minidump"
                                                           for h, _ in batch)]
        self.assertEqual(len(batches), 1)
        self.assertIn("event", [h["type"] for h, _ in batches[0]])

    def test_basic_assertion_merges_related_signals(self):
        asset = "[00:00:05]: Error: Could not find file: anim/farm_plant_gourd.zip\n"
        reports = self.run_case("av", LUA + asset * 3 + ASSERT)
        event = self.assert_event(reports, "DSTAssertion")
        self.assertEqual(event["tags"]["minidump"], "location-only")
        self.assertIn("0xc0000005", event["extra"]["native_fault"])
        self.assertIn("farm_plant_gourd.zip", str(event["exception"]))
        self.assertEqual(dict(reports)["attachment"].count(b"farm_plant_gourd"), 1)
        self.assertIn(b"(x3)", dict(reports)["attachment"])
        self.assertEqual(len(event["extra"]["related_lua"]), 1)

    def test_full_memory_flags_and_foreign_pid_rejected(self):
        event = self.assert_event(self.run_case("unsupported", detailed=True), "NativeCrash")
        self.assertFalse(self.dumps)
        self.assertEqual(event["tags"]["minidump"], "unsupported")
        self.run_case("av")
        def touch_old():
            os.utime(self.cwd / "donotstarvetogether_client.dmp")
        timer = threading.Timer(.35, touch_old)
        timer.start()
        try:
            self.assertEqual(self.run_case("clean", detailed=True), [])
        finally:
            timer.join()

    def test_distinct_errors_in_one_poll_and_repeat_in_later_poll(self):
        reports = self.run_case("lua", LUA + LUA.replace(":42", ":77"), later=LUA)
        errors = [json.loads(data)["exception"]["values"][0]["value"]
                  for kind, data in reports if kind == "event"]
        self.assertEqual(sorted(msg[-2:] for msg in errors), ["42", "77"])

    def test_detailed_retry_requires_detailed_consent(self):
        self.http.code = None
        try:
            self.assertEqual(self.run_case("av", detailed=True), [])
        finally:
            self.http.code = 200
        self.assertEqual(self.run_case("clean"), [])
        self.assertFalse(self.dumps)
        self.assert_event(self.run_case("clean", detailed=True), "NativeCrash")
        self.assertEqual(len(self.dumps), 1)

    def test_network_loss_then_retry(self):
        self.http.code = None
        try:
            self.assertEqual(self.run_case("lua", LUA), [])
        finally:
            self.http.code = 200
        cache = self.cwd / "StarveJIT/development/cache"
        self.assertTrue(list(cache.glob("*.envelope")))
        self.assertEqual(self.run_case("clean", enabled=False), [])
        self.assert_event(self.run_case("clean"), "LuaError")


if __name__ == "__main__":
    unittest.main(verbosity=2)
