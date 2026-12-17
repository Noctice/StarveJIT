"""Offline installer tests. Run with python3 tests/dst/test_linux_setup.py."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
INSTALL = REPO / "tools/install.sh"
CLIENT = "dontstarve_steam_x64.exe"
SERVER = "dontstarve_dedicated_server_nullrenderer_x64"
GAME = "Don't Starve Together"
WORKSHOP = "workshop/content/322330/3853257361"
OVERRIDE = '"dbghelp"="native,builtin"'
REG = ('WINE REGISTRY Version 2\n'
       r'[Software\\Wine\\AppDefaults\\dontstarve_steam_x64.exe\\DllOverrides] 123'
       '\n"dinput8"="builtin"\n"dbghelp"="builtin"\n')
PROXY = b"MZ [StarveJIT pid=... Lua 5.1 C API entrypoints redirected"


def write(path, data=b""):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode())
    return path


def game(lib, name=GAME, exe=CLIENT):
    root = lib / "steamapps/common" / name
    write(root / "bin64" / exe)
    return root


def registry(lib):
    return write(lib / "steamapps/compatdata/322330/pfx/user.reg", REG)


def package(root):
    root.mkdir(parents=True, exist_ok=True)
    shutil.copy(INSTALL, root / "install_linux.sh")
    for cmd in ("install", "uninstall"):
        shutil.copy(REPO / "dst" / "scripts" / ("starvejit-dst-win64-" + cmd), root / (cmd + "_proton.sh"))
    write(root / "bin64/dbghelp.dll", PROXY)
    write(root / "linux64/starvejit-dst-launch", '#!/bin/sh\n# libstarvejit_dst.so\n')
    for so in ("libstarvejit.so", "libstarvejit_dst.so"):
        write(root / "linux64" / so, b"test library")
    for directory, exe in (("bin64", "StarveJITReporter.exe"), ("linux64", "starvejit-reporter")):
        for name in ("reporter.version", "dsn.txt", exe):
            write(root / directory / "StarveJIT" / name, b"fixture")
    return root


class Setup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.steam = self.home / ".local/share/Steam"
        self.second = self.home / "SD 卡 [1] $USER!"
        self.pkg = package(self.home / "压缩包 [zip]")
        self.env = {"HOME": str(self.home), "PATH": os.environ["PATH"],
                    "XDG_DATA_DIRS": str(self.home / "xdg"), "LANG": "C.UTF-8"}

    def invoke(self, *args, script=INSTALL, fail=False, pipe=False):
        cmd = ["bash", "-s", "--"] if pipe else ["bash", str(script)]
        res = subprocess.run([*cmd, *args], env=self.env, cwd=self.home, text=True,
                             capture_output=True, input=INSTALL.read_text() if pipe else "",
                             timeout=12)
        self.assertEqual(res.returncode != 0, fail, res.stdout + res.stderr)
        return res.stdout + res.stderr

    def library(self):
        write(self.steam / "steamapps/libraryfolders.vdf",
              f'"libraryfolders" {{ "1" {{ "path" "{self.second}" }} }}')

    def test_moved_game_and_empty_old_prefix(self):
        self.library()
        old_reg = registry(self.steam)
        old_reg.unlink()
        dst = game(self.second)
        reg = registry(self.second)
        args = ["--proton", "--package", self.pkg]
        out = self.invoke(*args, "--dry-run", pipe=True)
        self.assertIn(str(reg), out)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())
        self.assertEqual(reg.read_text(), REG)
        self.invoke(*args, pipe=True)
        self.assertEqual((dst / "bin64/dbghelp.dll").read_bytes(), PROXY)
        self.assertFalse(old_reg.exists())
        self.assertEqual(reg.read_text().count(OVERRIDE), 2)
        self.invoke("--uninstall", "--proton", pipe=True)
        self.assertEqual(reg.read_text(), REG)

    def test_manifest_beats_stale_files_and_wrong_prefix(self):
        self.library()
        ghost = game(self.steam)
        old_reg = registry(self.steam)
        dst = game(self.second, "My DST")
        write(self.second / "steamapps/appmanifest_322330.acf",
              '"AppState" { "appid" "322330" "installdir" "My DST" }')
        reg = registry(self.second)
        self.invoke(script=self.pkg / "install_proton.sh")
        self.assertEqual(old_reg.read_text(), REG)
        self.assertFalse((ghost / "bin64/dbghelp.dll").exists())
        self.assertTrue((dst / "bin64/dbghelp.dll").is_file())
        self.assertIn(OVERRIDE, reg.read_text())
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)

    def test_root_variants(self):
        for rel in (".steam/root", ".steam/steam", ".steam/debian-installation",
                    ".var/app/com.valvesoftware.Steam/data/Steam",
                    ".var/app/com.valvesoftware.Steam/.local/share/Steam",
                    "snap/steam/common/.local/share/Steam", "custom/Steam"):
            with self.subTest(root=rel):
                root = self.home / rel
                self.env["XDG_DATA_HOME"] = str(self.home / "custom")
                dst = game(root)
                reg = registry(root)
                out = self.invoke("--dry-run", script=self.pkg / "install_proton.sh")
                self.assertIn(str(dst), out)
                self.assertIn(str(reg), out)
                (dst / "bin64" / CLIENT).unlink()
                reg.unlink()

    def test_desktop_and_legacy_vdf(self):
        custom = self.home / "custom Steam"
        write(custom / "config/libraryfolders.vdf", f'"1" "{self.second}"')
        dst = game(self.second)
        registry(self.second)
        write(self.home / "xdg/applications/steam.desktop",
              f'[Desktop Entry]\nName=Steam\nExec=env TEST=foo "{custom}/steam.sh" %U\n')
        write(self.home / ".local/share/applications/dst.desktop",
              f'[Desktop Entry]\nExec=steam steam://rungameid/322330 ; touch "{self.home}/bad"\n')
        self.assertIn(str(dst), self.invoke("--dry-run", script=self.pkg / "install_proton.sh"))
        self.assertFalse((self.home / "bad").exists())

    def test_custom_protocol_handler_and_symlinked_aliases(self):
        root = self.home / "My Games"
        dst = game(root)
        reg = registry(root)
        write(self.home / "xdg/applications/custom.desktop",
              f'[Desktop Entry]\nName=Games\nMimeType=x-scheme-handler/steam;\n'
              f'Path={root}\nExec=games %U\n')
        self.assertIn(str(dst), self.invoke("--proton", "--dry-run"))
        (self.home / ".steam").mkdir()
        for alias in ("root", "steam"):
            (self.home / ".steam" / alias).symlink_to(root)
        self.assertEqual(self.invoke("--proton", "--dry-run").count(f"Proton registry: {reg}\n"), 1)

    def test_ambiguous_and_manual_paths(self):
        self.library()
        a, b = game(self.steam), game(self.second)
        first, second = registry(self.steam), registry(self.second)
        install = self.pkg / "install_proton.sh"
        self.assertIn("--dst-dir", self.invoke(script=install, fail=True))
        self.invoke(b, self.home / "missing", script=install, fail=True)
        self.assertFalse((b / "bin64/dbghelp.dll").exists())
        self.invoke(b / "bin64", script=install)
        self.assertIn(OVERRIDE, second.read_text())
        self.assertEqual(first.read_text(), REG)
        self.assertFalse((a / "bin64/dbghelp.dll").exists())
        self.invoke(b, second.parent.parent, script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(second.read_text(), REG)
        self.env.update(DST_DIR=str(b), COMPAT_DIR=str(first.parent))
        self.invoke(script=install)
        self.assertEqual(second.read_text(), REG)
        self.assertIn(OVERRIDE, first.read_text())

    def test_ambiguous_prefix_and_first_launch(self):
        self.library()
        reg1 = registry(self.steam)
        reg2 = registry(self.second)
        dst = game(self.home / "third")
        install = self.pkg / "install_proton.sh"
        self.assertIn("--compat-dir", self.invoke(dst, script=install, fail=True))
        reg1.unlink()
        self.invoke(dst, script=install)
        self.assertIn(OVERRIDE, reg2.read_text())
        self.invoke(dst, script=self.pkg / "uninstall_proton.sh")
        reg2.unlink()
        self.assertIn("WINEDLLOVERRIDES", self.invoke(dst, script=install))
        self.assertFalse(reg2.exists())

    def test_preserve_existing_dll_and_user_changes(self):
        dst = game(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"third party")
        reg = registry(self.steam)
        install, remove = self.pkg / "install_proton.sh", self.pkg / "uninstall_proton.sh"
        self.invoke(script=install)
        once = reg.read_text()
        self.invoke(script=install)
        self.assertEqual(once, reg.read_text())
        self.invoke(script=remove)
        self.invoke(script=remove)
        self.assertEqual(dll.read_bytes(), b"third party")
        self.assertEqual(reg.read_text(), REG)
        reg.write_text(REG.replace('"dbghelp"="builtin"', '"dbghelp"="native"'))
        self.invoke(script=install)
        self.invoke(script=remove)
        self.assertIn('"dbghelp"="native"', reg.read_text())
        self.invoke(script=install)
        reg.write_text(reg.read_text().replace(OVERRIDE, '"dbghelp"="manual"'))
        self.invoke(script=remove)
        self.assertIn('"dbghelp"="manual"', reg.read_text())
        write(dll.with_name("dbghelp.dll.bak"), b"keep")
        self.invoke(script=install, fail=True)
        self.assertEqual(dll.read_bytes(), b"third party")

    def test_cross_library_prefix_and_replaced_dll(self):
        dst = game(self.steam)
        default, custom = registry(self.steam), registry(self.second)
        dll = dst / "bin64/dbghelp.dll"
        self.invoke(dst, custom.parent, script=self.pkg / "install_proton.sh")
        custom.write_text(custom.read_text().replace(OVERRIDE, '"dbghelp"="manual"'))
        self.invoke(script=self.pkg / "install_proton.sh")
        self.assertIn(OVERRIDE, custom.read_text())
        write(dll, b"new third-party DLL")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(default.read_text(), REG)
        self.assertIn('"dbghelp"="manual"', custom.read_text())
        self.assertEqual(dll.read_bytes(), b"new third-party DLL")
        self.assertFalse((dst / "bin64/StarveJIT").exists())

    def test_moved_library_and_explicit_prefix_change(self):
        dst = game(self.steam)
        local, custom = registry(self.steam), registry(self.second)
        install = self.pkg / "install_proton.sh"
        self.invoke(dst, custom.parent, script=install)
        self.invoke(dst, local.parent, script=self.pkg / "uninstall_proton.sh", fail=True)
        self.assertIn(OVERRIDE, custom.read_text())
        self.invoke(dst, local.parent, script=install)
        self.assertEqual(custom.read_text(), REG)
        self.assertIn(OVERRIDE, local.read_text())
        moved = self.home / "moved"
        self.steam.rename(moved)
        self.invoke(moved / dst.relative_to(self.steam), script=self.pkg / "uninstall_proton.sh")
        self.assertEqual((moved / local.relative_to(self.steam)).read_text(), REG)

    def test_missing_dll_and_modified_backup(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"original")
        self.invoke(script=self.pkg / "install_proton.sh")
        backup = write(dll.with_name("dbghelp.dll.bak"), b"modified")
        self.invoke("--uninstall", "--proton", fail=True)
        self.assertEqual(dll.read_bytes(), PROXY)
        self.assertEqual(backup.read_bytes(), b"modified")
        backup.write_bytes(b"original")
        dll.unlink()
        self.invoke("--uninstall", "--proton")
        self.assertEqual(dll.read_bytes(), b"original")
        self.assertEqual(reg.read_text(), REG)

    def test_reinstall_with_existing_prefix(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        self.invoke(script=self.pkg / "install_proton.sh")
        shutil.rmtree(dst)
        other = game(self.second)
        self.invoke(other, reg.parent, script=self.pkg / "install_proton.sh", fail=True)
        self.assertFalse((other / "bin64/dbghelp.dll").exists())
        game(self.steam)
        self.invoke(script=self.pkg / "install_proton.sh")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)

    def test_upgrade_legacy_registry_backup(self):
        dst = game(self.steam)
        write(dst / "bin64/dbghelp.dll", PROXY + b" old")
        reg = registry(self.steam)
        backup = write(reg.with_name("user.reg.starvejit.bak"), REG)
        reg.write_text(REG.replace('"dbghelp"="builtin"', OVERRIDE))
        self.invoke(script=self.pkg / "install_proton.sh")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)
        self.assertEqual(backup.read_text(), REG)

    def test_rollback_on_late_write_failure(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"original")
        dll.chmod(0o640)
        game(self.steam, GAME + " Dedicated Server", SERVER)
        # The first target creates a regular file here. Trying to create
        # the server directory at that path must roll back both targets.
        self.env["STARVEJIT_SERVER_DIR"] = str(dst / "bin64/StarveJIT/StarveJITReporter.exe")
        out = self.invoke("--package", self.pkg, fail=True)
        self.assertIn(f"Write {reg}\n", out)
        self.assertEqual(reg.read_text(), REG)
        self.assertEqual(list(reg.parent.iterdir()), [reg])
        self.assertEqual(dll.read_bytes(), b"original")
        self.assertEqual(dll.stat().st_mode & 0o777, 0o640)
        self.assertEqual(sorted(p.name for p in dll.parent.iterdir()), ["dbghelp.dll", CLIENT])

    def test_one_liner_both_targets_and_server_uninstall_without_game(self):
        self.library()
        dst = game(self.second)
        registry(self.second)
        server = game(self.second, "Custom Server", SERVER)
        write(self.second / "steamapps/appmanifest_343050.acf", '"installdir" "Custom Server"')
        ws = package(self.second / "steamapps" / WORKSHOP)
        self.invoke(pipe=True)
        srv = self.home / ".local/share/StarveJIT"
        self.assertTrue((srv / "starvejit-dst-launch").is_file())
        self.assertTrue((dst / "bin64/dbghelp.dll").is_file())
        self.assertEqual((srv / "libstarvejit.so").read_bytes(),
                         (ws / "linux64/libstarvejit.so").read_bytes())
        keep = write(srv / "custom.cfg", "keep")
        (server / "bin64" / SERVER).unlink()
        self.invoke("--uninstall", "--server", pipe=True)
        self.assertFalse((srv / "starvejit-dst-launch").exists())
        self.assertEqual(keep.read_text(), "keep")
        self.assertTrue((dst / "bin64/dbghelp.dll").is_file())
        self.invoke("--uninstall", "--proton", pipe=True)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())

    def test_external_server_install(self):
        server = game(self.home, "SteamCMD", SERVER)
        dest = self.home / "runtime"
        self.env["STARVEJIT_SERVER_DIR"] = str(dest)
        self.invoke("--server-dir", server / "bin64" / SERVER, "--package", self.pkg)
        self.assertTrue(os.access(dest / "starvejit-dst-launch", os.X_OK))
        self.invoke("--server", "--uninstall")
        self.assertFalse(dest.exists())
        write(dest / "libstarvejit.so", b"unrelated")
        self.invoke("--server", "--uninstall", fail=True)
        self.assertEqual((dest / "libstarvejit.so").read_bytes(), b"unrelated")

    def test_incomplete_package_and_stale_workshop(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        ws = package(self.steam / "steamapps" / WORKSHOP)
        for bad_rt in (b"libwinpthread-1.dll", b"libssp-0.dll", b"libgomp-1.dll"):
            write(ws / "bin64/dbghelp.dll", PROXY + b"\x00" + bad_rt + b"\x00")
            self.invoke("--package", ws, "--proton", fail=True)
        preview = self.invoke("--dry-run", "--proton")
        self.assertIn("GitHub", preview)
        self.assertIn(f"Write {dst}/bin64/dbghelp.dll", preview)
        (self.pkg / "bin64/StarveJIT/dsn.txt").unlink()
        self.invoke(script=self.pkg / "install_proton.sh", fail=True)
        shutil.rmtree(self.pkg / "bin64/StarveJIT")
        self.invoke(script=self.pkg / "install_proton.sh", fail=True)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())
        self.assertEqual(reg.read_text(), REG)

    def test_legacy_proton_uninstall_with_missing_or_replaced_dll(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        # Simulate legacy v1.1.3 install (no proton-install.json): reporter dir +
        # user.reg override + user.reg.starvejit.bak, with dbghelp.dll deleted by AV.
        for name in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            write(dst / "bin64/StarveJIT" / name, b"fixture")
        write(reg.with_name("user.reg.starvejit.bak"), REG)
        reg.write_text(REG.replace('"dbghelp"="builtin"', OVERRIDE))
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertFalse((dst / "bin64/StarveJIT").exists())
        self.assertEqual(reg.read_text(), REG)

        # Same legacy layout, but dbghelp.dll was replaced by a third-party DLL.
        for name in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            write(dst / "bin64/StarveJIT" / name, b"fixture")
        dll = write(dst / "bin64/dbghelp.dll", b"third party")
        reg.write_text(REG.replace('"dbghelp"="builtin"', OVERRIDE))
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(dll.read_bytes(), b"third party")
        self.assertFalse((dst / "bin64/StarveJIT").exists())
        self.assertEqual(reg.read_text(), REG)

        # Modern install where both dbghelp.dll and StarveJIT/ were deleted,
        # leaving only user.reg override + user.reg.starvejit.json.
        dll.unlink()
        self.invoke(script=self.pkg / "install_proton.sh")
        dll.unlink()
        shutil.rmtree(dst / "bin64/StarveJIT")
        self.assertTrue(reg.with_name("user.reg.starvejit.json").is_file())
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)
        self.assertFalse(reg.with_name("user.reg.starvejit.json").exists())

    def test_repo_layout_bin_install_linux_server(self):
        repo = self.home / "repo"
        (repo / "bin").mkdir(parents=True)
        shutil.copy(INSTALL, repo / "bin/install_linux.sh")
        write(repo / "lib/libstarvejit.so", b"vm-so")
        write(repo / "lib/libstarvejit_dst.so", b"dst-so")
        write(repo / "bin/starvejit-dst-launch", "#!/bin/sh\n# libstarvejit_dst.so\n")
        server = game(self.home, "RepoServer", SERVER)
        dest = self.home / "srv_tools"
        self.env["STARVEJIT_SERVER_DIR"] = str(dest)
        self.invoke("--server", "--server-dir", server, script=repo / "bin/install_linux.sh")
        self.assertEqual((dest / "libstarvejit.so").read_bytes(), b"vm-so")
        self.assertEqual((dest / "libstarvejit_dst.so").read_bytes(), b"dst-so")
        self.assertTrue(os.access(dest / "starvejit-dst-launch", os.X_OK))
        self.invoke("--server", "--uninstall", script=repo / "bin/install_linux.sh")
        self.assertFalse(dest.exists())

        # Also test fallback to dst/scripts/starvejit-dst-launch when bin/ launcher is absent.
        (repo / "bin/starvejit-dst-launch").unlink()
        write(repo / "dst/scripts/starvejit-dst-launch", "#!/bin/sh\n# libstarvejit_dst.so\n")
        self.invoke("--server", "--server-dir", server, script=repo / "bin/install_linux.sh")
        self.assertTrue((dest / "starvejit-dst-launch").is_file())
        self.invoke("--server", "--uninstall", script=repo / "bin/install_linux.sh")
        self.assertFalse(dest.exists())

    def test_server_dir_inside_win64_package_does_not_target_proton(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        server = game(self.steam, GAME + " Dedicated Server", SERVER)
        win64_pkg = self.home / "win64-dst"
        win64_pkg.mkdir()
        shutil.copy(INSTALL, win64_pkg / "install_linux.sh")
        write(win64_pkg / "dbghelp.dll", PROXY)
        for name in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            write(win64_pkg / "StarveJIT" / name, b"fixture")
        # Even with DST_DIR set in env, explicit --server-dir must target server and fail cleanly.
        self.env["DST_DIR"] = str(dst)
        out = self.invoke("--dry-run", "--server-dir", server,
                          script=win64_pkg / "install_linux.sh", fail=True)
        self.assertIn("libstarvejit.so", out)
        self.assertNotIn("Proton game:", out)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())
        self.assertEqual(reg.read_text(), REG)

        # Symmetric: --dst-dir inside a linux-server-only package must not target server.
        srv_pkg = self.home / "linux-server"
        srv_pkg.mkdir()
        shutil.copy(INSTALL, srv_pkg / "install_linux.sh")
        write(srv_pkg / "libstarvejit.so", b"vm")
        write(srv_pkg / "libstarvejit_dst.so", b"dst")
        write(srv_pkg / "starvejit-dst-launch", "#!/bin/sh\n# libstarvejit_dst.so\n")
        self.env.pop("DST_DIR", None)
        self.env["DST_SERVER_DIR"] = str(server)
        out = self.invoke("--dry-run", "--dst-dir", dst,
                          script=srv_pkg / "install_linux.sh", fail=True)
        self.assertIn("dbghelp.dll", out)
        self.assertNotIn("Linux server tools:", out)

    def test_user_reg_uninstall_removes_time_only_section(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        self.invoke(script=self.pkg / "install_proton.sh")
        # Simulate Wine rewriting user.reg with a #time=... metadata line under the
        # server DllOverrides section created by StarveJIT.
        srv_sec = r"[Software\\Wine\\AppDefaults\\dontstarve_dedicated_server_nullrenderer_x64.exe\\DllOverrides]"
        content = reg.read_text()
        idx = content.index(srv_sec)
        nl = content.index("\n", idx) + 1
        reg.write_text(content[:nl] + "#time=1dc6a1234567890\n" + content[nl:])
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        after = reg.read_text()
        self.assertNotIn("dontstarve_dedicated_server_nullrenderer_x64.exe", after)
        self.assertNotIn("#time=1dc6a1234567890", after)
        self.assertEqual(after, REG)


if __name__ == "__main__":
    unittest.main()
