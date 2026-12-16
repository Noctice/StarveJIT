#!/usr/bin/env python3
"""Publish StarveJIT to Steam Workshop via the running Steam desktop client.

Why this script exists instead of raw `steamcmd +workshop_build_item`:
  1. DST checks the Workshop item's `version:<ver>` tag against `modinfo.lua`'s
     `version`. `steamcmd +workshop_build_item` VDF files cannot set Workshop
     tags, leaving stale `version:<old>` tags that trap subscribers in DST's
     infinite "Mod Out of Date" update loop.
  2. `steamcmd +login` starts a competing Steam login session that kicks the
     running Steam desktop client offline and breaks Steam Cloud Sync.

This tool calls the Steamworks flat C API (`ISteamUGC_v016` + `ISteamUtils_v010`)
through the already-running Steam desktop client (`SteamAppId=322330`), atomically
updating content, metadata, and exact tags (`client_only_mod`, `tweak`, `utility`,
`version:<ver>`), then verifying live tags via Steam Web API `GetPublishedFileDetails`.
"""

import argparse
import ctypes
import json
import os
from pathlib import Path
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_APP_ID = 322330
DEFAULT_PUBLISHED_FILE_ID = 3853257361
DEFAULT_TITLE = "StarveJIT"
DEFAULT_VISIBILITY = 0  # k_ERemoteStoragePublishedFileVisibilityPublic
BASE_TAGS = ("client_only_mod", "tweak", "utility")

SUBMIT_ITEM_UPDATE_CALLBACK_ID = 3404  # SubmitItemUpdateResult_t::k_iCallback
K_ERESULT_OK = 1

DEFAULT_STEAM_API_CANDIDATES = (
    "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together Dedicated Server/bin64/lib64/libsteam_api.so",
    "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/bin64/lib64/libsteam_api.so",
    str(Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together Dedicated Server/bin64/lib64/libsteam_api.so"),
    str(Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together/bin64/lib64/libsteam_api.so"),
)

GET_PUBLISHED_FILE_DETAILS_URL = (
    "https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/"
)

ITEM_UPDATE_STATUS_NAMES = {
    0: "Invalid",
    1: "PreparingConfig",
    2: "PreparingContent",
    3: "UploadingContent",
    4: "UploadingPreviewFile",
    5: "CommittingChanges",
}

ERESULT_NAMES = {
    1: "k_EResultOK",
    2: "k_EResultFail",
    3: "k_EResultNoConnection",
    8: "k_EResultInvalidParam",
    9: "k_EResultFileNotFound",
    15: "k_EResultAccessDenied",
    16: "k_EResultTimeout",
    20: "k_EResultServiceUnavailable",
    21: "k_EResultNotLoggedOn",
    24: "k_EResultInsufficientPrivilege",
    25: "k_EResultLimitExceeded",
    29: "k_EResultDuplicateRequest",
    44: "k_EResultLockingFailed",
}


class SteamParamStringArray_t(ctypes.Structure):
    if sys.version_info >= (3, 14):
        _layout_ = "ms"
    _pack_ = 4
    _fields_ = [
        ("m_ppStrings", ctypes.POINTER(ctypes.c_char_p)),
        ("m_nNumStrings", ctypes.c_int32),
    ]


class SubmitItemUpdateResult_t(ctypes.Structure):
    if sys.version_info >= (3, 14):
        _layout_ = "ms"
    _pack_ = 4
    _fields_ = [
        ("m_eResult", ctypes.c_int32),
        ("m_bUserNeedsToAcceptWorkshopLegalAgreement", ctypes.c_bool),
        ("m_nPublishedFileId", ctypes.c_uint64),
    ]


def parse_modinfo_version(modinfo_path: Path) -> str:
    if not modinfo_path.is_file():
        raise FileNotFoundError(f"Missing modinfo.lua: {modinfo_path}")
    text = modinfo_path.read_text(encoding="utf-8")
    m = re.search(r'(?m)^version\s*=\s*"([^"]+)"', text)
    if not m:
        raise ValueError(f"Could not parse version = \"...\" from {modinfo_path}")
    ver = m.group(1).strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", ver):
        raise ValueError(f"Unexpected version format in {modinfo_path}: {ver!r}")
    return ver


def build_tags(version: str) -> list[str]:
    return [*BASE_TAGS, f"version:{version}"]


def resolve_steam_api_lib(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        if not p.is_file():
            raise FileNotFoundError(f"libsteam_api.so not found at {p}")
        return p
    env_lib = os.environ.get("STARVEJIT_STEAM_API_LIB")
    if env_lib:
        p = Path(env_lib).expanduser().resolve()
        if not p.is_file():
            raise FileNotFoundError(f"STARVEJIT_STEAM_API_LIB not found at {p}")
        return p
    for cand in DEFAULT_STEAM_API_CANDIDATES:
        p = Path(cand)
        if p.is_file():
            return p.resolve()
    raise FileNotFoundError(
        "Could not locate libsteam_api.so. Pass --steam-api-lib or set STARVEJIT_STEAM_API_LIB."
    )


def resolve_content_dir(explicit: str | None, version: str) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    versioned = REPO_ROOT / "dist" / "workshop" / f"v{version}" / "StarveJIT"
    if versioned.is_dir():
        return versioned
    return REPO_ROOT / "dist" / "workshop" / "StarveJIT"


def validate_content_dir(content_dir: Path, expected_version: str) -> None:
    if not content_dir.is_dir():
        raise FileNotFoundError(
            f"Workshop content directory not found: {content_dir}. "
            f"Run tools/release/package_workshop.sh --out dist/workshop/v{expected_version}/StarveJIT first."
        )
    staged_ver = parse_modinfo_version(content_dir / "modinfo.lua")
    if staged_ver != expected_version:
        raise ValueError(
            f"Staged {content_dir / 'modinfo.lua'} version {staged_ver!r} != repo version {expected_version!r}"
        )
    required_files = [
        "modmain.lua",
        "README.txt",
        "SHA256SUMS.txt",
        "install.ps1",
        "install_windows.bat",
        "uninstall_windows.bat",
        "diagnose_windows.bat",
        "install_linux.sh",
        "install_proton.sh",
        "uninstall_proton.sh",
        "bin64/dbghelp.dll",
        "bin64/StarveJIT/StarveJITReporter.exe",
        "bin64/StarveJIT/dsn.txt",
        "bin64/StarveJIT/reporter.version",
        "linux64/libstarvejit.so",
        "linux64/libstarvejit_dst.so",
        "linux64/starvejit-dst-launch",
        "linux64/StarveJIT/starvejit-reporter",
        "linux64/StarveJIT/dsn.txt",
        "linux64/StarveJIT/reporter.version",
    ]
    missing = [rel for rel in required_files if not (content_dir / rel).is_file() or (content_dir / rel).stat().st_size == 0]
    if missing:
        raise ValueError(f"Incomplete staged Workshop folder {content_dir}: missing/empty {', '.join(missing)}")
    for rv_rel in ("bin64/StarveJIT/reporter.version", "linux64/StarveJIT/reporter.version"):
        rv = (content_dir / rv_rel).read_text(encoding="utf-8").strip()
        if rv != expected_version:
            raise ValueError(f"{content_dir / rv_rel} is {rv!r}, expected {expected_version!r}")


def check_vdf_file(vdf_path: Path, expected_app_id: int, expected_file_id: int, expected_content_dir: Path | None) -> list[str]:
    if not vdf_path.is_file():
        raise FileNotFoundError(f"VDF file not found: {vdf_path}")
    text = vdf_path.read_text(encoding="utf-8", errors="replace")
    kv = {}
    for m in re.finditer(r'"([^"]+)"\s+"((?:[^"\\]|\\.)*)"', text):
        key = m.group(1).lower()
        if key not in kv:
            kv[key] = m.group(2)
    issues = []
    if kv.get("appid") != str(expected_app_id):
        issues.append(f"appid={kv.get('appid')!r} (expected {expected_app_id})")
    if kv.get("publishedfileid") != str(expected_file_id):
        issues.append(f"publishedfileid={kv.get('publishedfileid')!r} (expected {expected_file_id})")
    if expected_content_dir is not None and kv.get("contentfolder"):
        vdf_dir = Path(kv["contentfolder"]).resolve()
        if vdf_dir != expected_content_dir.resolve():
            issues.append(f"contentfolder={vdf_dir} (expected {expected_content_dir})")
    if kv.get("previewfile") and not Path(kv["previewfile"]).is_file():
        issues.append(f"previewfile does not exist: {kv['previewfile']}")
    print(f"[VDF-CHECK] Parsed {vdf_path}: appid={kv.get('appid')} publishedfileid={kv.get('publishedfileid')} title={kv.get('title')!r}")
    print(
        "[WARN] Do NOT upload via `steamcmd +workshop_build_item`: VDF uploads cannot set the "
        "Workshop `version:<ver>` tag (triggering DST's infinite 'Mod Out of Date' loop) and "
        "`steamcmd +login` kicks the running Steam desktop client offline (breaking Steam Cloud Sync)."
    )
    return issues


def load_steamworks_bindings(lib_path: Path) -> ctypes.CDLL:
    lib = ctypes.CDLL(str(lib_path))

    sigs = {
        "SteamAPI_Init": ([], ctypes.c_bool),
        "SteamAPI_Shutdown": ([], None),
        "SteamAPI_RunCallbacks": ([], None),
        "SteamAPI_SteamUGC_v016": ([], ctypes.c_void_p),
        "SteamAPI_SteamUtils_v010": ([], ctypes.c_void_p),
        "SteamAPI_ISteamUGC_StartItemUpdate": ([ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint64], ctypes.c_uint64),
        "SteamAPI_ISteamUGC_SetItemTitle": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemDescription": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemVisibility": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_int], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemPreview": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemContent": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemTags": (
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(SteamParamStringArray_t)],
            ctypes.c_bool,
        ),
        "SteamAPI_ISteamUGC_SubmitItemUpdate": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_uint64),
        "SteamAPI_ISteamUGC_GetItemUpdateProgress": (
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64)],
            ctypes.c_int,
        ),
        "SteamAPI_ISteamUtils_IsAPICallCompleted": (
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_bool)],
            ctypes.c_bool,
        ),
        "SteamAPI_ISteamUtils_GetAPICallFailureReason": ([ctypes.c_void_p, ctypes.c_uint64], ctypes.c_int),
        "SteamAPI_ISteamUtils_GetAPICallResult": (
            [
                ctypes.c_void_p,
                ctypes.c_uint64,
                ctypes.c_void_p,
                ctypes.c_int,
                ctypes.c_int,
                ctypes.POINTER(ctypes.c_bool),
            ],
            ctypes.c_bool,
        ),
    }
    for name, (argtypes, restype) in sigs.items():
        fn = getattr(lib, name)
        fn.argtypes = argtypes
        fn.restype = restype
    return lib


def fetch_published_file_details(published_file_id: int, timeout: int = 20) -> dict:
    payload = urllib.parse.urlencode(
        {"itemcount": "1", "publishedfileids[0]": str(published_file_id)}
    ).encode("ascii")
    req = urllib.request.Request(
        GET_PUBLISHED_FILE_DETAILS_URL,
        data=payload,
        headers={"User-Agent": "StarveJIT-Workshop-Publisher"},
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        raw = json.loads(resp.read().decode("utf-8"))
    details = raw.get("response", {}).get("publishedfiledetails", [])
    if not details:
        raise RuntimeError(f"Empty publishedfiledetails response for {published_file_id}")
    item = details[0]
    if item.get("result") != 1:
        raise RuntimeError(f"Steam Web API returned result={item.get('result')} for {published_file_id}")
    return item


def verify_live_tags(published_file_id: int, expected_version: str, retries: int = 6, delay: float = 3.0) -> list[str]:
    want_tag = f"version:{expected_version}"
    last_tags: list[str] = []
    for attempt in range(1, retries + 1):
        item = fetch_published_file_details(published_file_id)
        tags = [t.get("tag", "") for t in item.get("tags", []) if isinstance(t, dict)]
        last_tags = tags
        if want_tag in tags and all(t in tags for t in BASE_TAGS):
            return tags
        if attempt < retries:
            time.sleep(delay)
    raise RuntimeError(
        f"Live Workshop item {published_file_id} tags {last_tags!r} missing required tag {want_tag!r} "
        f"(expected {build_tags(expected_version)!r})"
    )


def publish_live(
    lib: ctypes.CDLL,
    app_id: int,
    published_file_id: int,
    title: str,
    description: str | None,
    visibility: int,
    preview_file: Path | None,
    content_dir: Path | None,
    tags: list[str],
    changenote: str,
    tags_only: bool,
    timeout: int,
) -> SubmitItemUpdateResult_t:
    os.environ["SteamAppId"] = str(app_id)
    os.environ["SteamGameId"] = str(app_id)

    if not lib.SteamAPI_Init():
        raise RuntimeError(
            f"SteamAPI_Init() failed for SteamAppId={app_id}. "
            "Ensure the Steam desktop client is running and logged into the Workshop owner account "
            "(do NOT use `steamcmd +login`, which kicks the desktop client offline)."
        )

    try:
        ugc = lib.SteamAPI_SteamUGC_v016()
        utils = lib.SteamAPI_SteamUtils_v010()
        if not ugc or not utils:
            raise RuntimeError(f"Failed to acquire Steamworks interfaces (ugc={ugc}, utils={utils})")

        handle = lib.SteamAPI_ISteamUGC_StartItemUpdate(ugc, app_id, published_file_id)
        if not handle:
            raise RuntimeError(f"StartItemUpdate({app_id}, {published_file_id}) returned invalid handle 0")

        if not tags_only:
            if not lib.SteamAPI_ISteamUGC_SetItemTitle(ugc, handle, title.encode("utf-8")):
                raise RuntimeError("SetItemTitle() returned false")
            if description is not None:
                if not lib.SteamAPI_ISteamUGC_SetItemDescription(ugc, handle, description.encode("utf-8")):
                    raise RuntimeError("SetItemDescription() returned false")
            if not lib.SteamAPI_ISteamUGC_SetItemVisibility(ugc, handle, visibility):
                raise RuntimeError(f"SetItemVisibility({visibility}) returned false")
            if preview_file is not None:
                if not lib.SteamAPI_ISteamUGC_SetItemPreview(ugc, handle, str(preview_file).encode("utf-8")):
                    raise RuntimeError(f"SetItemPreview({preview_file}) returned false")
            if content_dir is not None:
                if not lib.SteamAPI_ISteamUGC_SetItemContent(ugc, handle, str(content_dir).encode("utf-8")):
                    raise RuntimeError(f"SetItemContent({content_dir}) returned false")

        tag_bytes = [t.encode("utf-8") for t in tags]
        c_tag_array = (ctypes.c_char_p * len(tag_bytes))(*tag_bytes)
        param_tags = SteamParamStringArray_t(
            m_ppStrings=ctypes.cast(c_tag_array, ctypes.POINTER(ctypes.c_char_p)),
            m_nNumStrings=len(tag_bytes),
        )
        if not lib.SteamAPI_ISteamUGC_SetItemTags(ugc, handle, ctypes.byref(param_tags)):
            raise RuntimeError(f"SetItemTags({tags}) returned false")

        call_handle = lib.SteamAPI_ISteamUGC_SubmitItemUpdate(ugc, handle, changenote.encode("utf-8"))
        if not call_handle:
            raise RuntimeError("SubmitItemUpdate() returned invalid SteamAPICall_t 0")

        print(f"Submitted Workshop update for {published_file_id} (call={call_handle}); polling progress...")
        deadline = time.monotonic() + timeout
        io_failed = ctypes.c_bool(False)
        last_status = -1
        last_pct = -1

        while True:
            lib.SteamAPI_RunCallbacks()

            processed = ctypes.c_uint64(0)
            total = ctypes.c_uint64(0)
            status = lib.SteamAPI_ISteamUGC_GetItemUpdateProgress(
                ugc, handle, ctypes.byref(processed), ctypes.byref(total)
            )
            pct = int((processed.value * 100) // total.value) if total.value > 0 else -1
            if status != last_status or (pct >= 0 and pct // 10 != last_pct // 10):
                sname = ITEM_UPDATE_STATUS_NAMES.get(status, f"Status({status})")
                if total.value > 0:
                    print(f"  [{sname}] {processed.value}/{total.value} bytes ({pct}%)")
                elif status != 0:
                    print(f"  [{sname}]")
                last_status = status
                last_pct = pct

            if lib.SteamAPI_ISteamUtils_IsAPICallCompleted(utils, call_handle, ctypes.byref(io_failed)):
                break
            if time.monotonic() >= deadline:
                raise TimeoutError(f"Timed out after {timeout}s waiting for SubmitItemUpdateResult_t (3404)")
            time.sleep(0.2)

        if io_failed.value:
            reason = lib.SteamAPI_ISteamUtils_GetAPICallFailureReason(utils, call_handle)
            raise RuntimeError(f"SubmitItemUpdate API call failed (failure_reason={reason})")

        result = SubmitItemUpdateResult_t()
        res_failed = ctypes.c_bool(False)
        ok = lib.SteamAPI_ISteamUtils_GetAPICallResult(
            utils,
            call_handle,
            ctypes.byref(result),
            ctypes.sizeof(result),
            SUBMIT_ITEM_UPDATE_CALLBACK_ID,
            ctypes.byref(res_failed),
        )
        if not ok or res_failed.value:
            reason = lib.SteamAPI_ISteamUtils_GetAPICallFailureReason(utils, call_handle)
            raise RuntimeError(f"GetAPICallResult(3404) failed (ok={ok}, failed={res_failed.value}, reason={reason})")
        if result.m_eResult != K_ERESULT_OK:
            rname = ERESULT_NAMES.get(result.m_eResult, f"EResult({result.m_eResult})")
            raise RuntimeError(f"SubmitItemUpdateResult_t returned {rname} ({result.m_eResult})")
        return result
    finally:
        lib.SteamAPI_Shutdown()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Publish StarveJIT to Steam Workshop via Steamworks ISteamUGC_v016 "
            "(syncs version:<ver> tag and never kicks the running Steam desktop client)."
        )
    )
    parser.add_argument("--dry-run", action="store_true", help="Validate inputs, symbols, and live tags without mutating Workshop")
    parser.add_argument("--tags-only", action="store_true", help="Update only Workshop tags (skip content/description/preview upload)")
    parser.add_argument("--content-dir", help="Staged Workshop mod directory (default: dist/workshop/v<ver>/StarveJIT)")
    parser.add_argument("--vdf-check", type=Path, help="Validate a legacy workshop .vdf and warn against steamcmd upload")
    parser.add_argument("--changenote", help="Workshop changenote text (default: 'StarveJIT v<ver>')")
    parser.add_argument("--title", default=DEFAULT_TITLE, help=f"Workshop item title (default: {DEFAULT_TITLE!r})")
    parser.add_argument(
        "--description-file",
        type=Path,
        default=REPO_ROOT / "workshop" / "description_zh.txt",
        help="Workshop BBCode description file (default: workshop/description_zh.txt)",
    )
    parser.add_argument(
        "--preview-file",
        type=Path,
        default=REPO_ROOT / "workshop" / "icon.png",
        help="Workshop preview image (default: workshop/icon.png)",
    )
    parser.add_argument("--published-file-id", type=int, default=DEFAULT_PUBLISHED_FILE_ID)
    parser.add_argument("--app-id", type=int, default=DEFAULT_APP_ID)
    parser.add_argument("--visibility", type=int, default=DEFAULT_VISIBILITY, choices=(0, 1, 2, 3))
    parser.add_argument("--steam-api-lib", help="Path to libsteam_api.so (or env STARVEJIT_STEAM_API_LIB)")
    parser.add_argument("--timeout", type=int, default=300, help="SubmitItemUpdate poll timeout in seconds")
    parser.add_argument("--no-verify-live", action="store_true", help="Skip Steam Web API GetPublishedFileDetails query")
    args = parser.parse_args(argv)

    version = parse_modinfo_version(REPO_ROOT / "workshop" / "modinfo.lua")
    tags = build_tags(version)
    changenote = args.changenote or f"StarveJIT v{version}"

    description_file = args.description_file.expanduser().resolve()
    preview_file = args.preview_file.expanduser().resolve()
    description_text: str | None = None
    content_dir: Path | None = None

    if not args.tags_only:
        if not description_file.is_file() or description_file.stat().st_size == 0:
            raise FileNotFoundError(f"Description file missing or empty: {description_file}")
        description_text = description_file.read_text(encoding="utf-8")
        if f"v{version}" not in description_text:
            raise ValueError(f"{description_file} does not mention v{version}")
        if not preview_file.is_file() or preview_file.stat().st_size == 0:
            raise FileNotFoundError(f"Preview image missing or empty: {preview_file}")
        content_dir = resolve_content_dir(args.content_dir, version)
        validate_content_dir(content_dir, version)

    if args.vdf_check is not None:
        vdf_issues = check_vdf_file(args.vdf_check.expanduser().resolve(), args.app_id, args.published_file_id, content_dir)
        if vdf_issues:
            raise ValueError("VDF check failed: " + "; ".join(vdf_issues))

    steam_api_lib = resolve_steam_api_lib(args.steam_api_lib)
    lib = load_steamworks_bindings(steam_api_lib)

    print(f"StarveJIT Workshop Publisher (v{version})")
    print(f"  App ID:            {args.app_id}")
    print(f"  PublishedFileId:   {args.published_file_id}")
    print(f"  Mode:              {'dry-run' if args.dry_run else ('tags-only' if args.tags_only else 'full-update')}")
    print(f"  Steamworks lib:    {steam_api_lib} (ISteamUGC_v016 + ISteamUtils_v010 loaded)")
    print(f"  Planned tags:      {tags}")
    if not args.tags_only:
        print(f"  Title:             {args.title}")
        print(f"  Visibility:        {args.visibility}")
        print(f"  Description:       {description_file} ({len(description_text or '')} chars)")
        print(f"  Preview:           {preview_file} ({preview_file.stat().st_size} bytes)")
        print(f"  Content dir:       {content_dir}")
    print(f"  Changenote:        {changenote}")

    # Warn if a stale local dev copy exists alongside the Steam Workshop subscription.
    for dst_mods in (
        Path("/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/mods/StarveJIT"),
        Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together/mods/StarveJIT",
    ):
        if dst_mods.exists():
            print(f"[WARN] Local dev mod folder detected at {dst_mods}; remove it to avoid duplicating workshop-{args.published_file_id} in DST.")

    if args.dry_run:
        if not args.no_verify_live:
            try:
                live = fetch_published_file_details(args.published_file_id)
                live_tags = [t.get("tag", "") for t in live.get("tags", []) if isinstance(t, dict)]
                match_str = "IN SYNC" if f"version:{version}" in live_tags else f"OUT OF SYNC (missing version:{version})"
                print(f"  Live Workshop:     title={live.get('title')!r} visibility={live.get('visibility')} tags={live_tags} [{match_str}]")
            except (urllib.error.URLError, RuntimeError, OSError) as exc:
                print(f"  [WARN] Could not query live Steam Web API during dry-run: {exc}", file=sys.stderr)
        print("[OK] Dry-run complete (no SteamAPI_Init called, zero live mutations).")
        return 0

    result = publish_live(
        lib=lib,
        app_id=args.app_id,
        published_file_id=args.published_file_id,
        title=args.title,
        description=description_text,
        visibility=args.visibility,
        preview_file=None if args.tags_only else preview_file,
        content_dir=content_dir,
        tags=tags,
        changenote=changenote,
        tags_only=args.tags_only,
        timeout=args.timeout,
    )
    print(
        f"[OK] SubmitItemUpdate succeeded: publishedfileid={result.m_nPublishedFileId}, "
        f"legal_agreement_needed={result.m_bUserNeedsToAcceptWorkshopLegalAgreement}"
    )

    if not args.no_verify_live:
        live_tags = verify_live_tags(args.published_file_id, version)
        print(f"[OK] Live Steam Web API verified tags: {live_tags}")

    print(f"URL: https://steamcommunity.com/sharedfiles/filedetails/?id={args.published_file_id}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        sys.exit(1)
