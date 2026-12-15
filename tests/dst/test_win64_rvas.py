"""Test the Win64 profile verifier, with optional integration checks on local DST builds."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import verify_win64_rvas as verifier


class Win64Profiles(unittest.TestCase):
    def test_profile_metadata_is_not_empty(self):
        refs, signatures, methods = verifier.parse_srv_c_metadata(
            verifier.DEFAULT_SRV_C, verifier.DEFAULT_HDR)
        # Build 765779 used to print success with zero parsed definitions.
        self.assertGreaterEqual(len(refs), 279)
        self.assertGreaterEqual(len(signatures), 145)
        self.assertGreaterEqual(len(methods), 259)
        self.assertIn((6, "FindEntities"), methods)
        self.assertNotEqual(*signatures["spatial.tagset_add_tag"][:2])
        self.assertIn(0, signatures["core.em_update"][2])
        self.assertEqual(signatures["spatial.query_raw"], signatures["spatial.query_cached"])
        self.assertIn("bullet.phys_update_active", refs)
        self.assertIn("bullet.phys_update_active", signatures)
        self.assertIn("direct.fn_fol_set_offset", signatures)
        inj_refs, inj_sigs = verifier.parse_inject_c_metadata(verifier.DEFAULT_INJ_C)
        expected_stdlib = {
            "stdlib.luaopen_io",
            "stdlib.luaopen_os",
            "stdlib.luaopen_package",
            "stdlib.db_errorfb",
            "stdlib.lua_geterror",
            "stdlib.lual_loadfile",
        }
        self.assertEqual(inj_refs, expected_stdlib)
        self.assertEqual(set(inj_sigs.keys()), expected_stdlib)

    def test_reject_screen_picker(self):
        server = os.environ.get("DST_WIN64_SERVER", verifier.DEFAULT_SRV)
        client = os.environ.get("DST_WIN64_CLIENT", verifier.DEFAULT_CLI)
        if not all(Path(f).is_file() for f in (client, server)):
            self.skipTest("Set DST_WIN64_SERVER and DST_WIN64_CLIENT for Build 765779")
        cmd = [sys.executable, verifier.__file__, "--server", server, "--client", client]
        output = subprocess.check_output(cmd, text=True)
        self.assertIn("client spatial.query_raw: unique match at 0x120330", output)
        with tempfile.TemporaryDirectory() as tmp:
            header = Path(tmp) / "wrong.h"
            header.write_text(Path(verifier.DEFAULT_HDR).read_text().replace("0x120330UL", "0x122040UL"))
            result = subprocess.run([*cmd, "--header", header], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("client spatial.query_raw: expected unique RVA", result.stdout)
        self.assertIn("direct targets differ", result.stdout)


if __name__ == "__main__":
    unittest.main()
