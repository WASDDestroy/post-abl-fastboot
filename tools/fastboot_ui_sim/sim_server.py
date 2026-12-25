#!/usr/bin/env python3
"""
Host Fastboot UI rendering simulator for PABL-FB.
Compiles the actual firmware UI C sources (DrawUI.c, FastbootMenu.c, UnlockMenu.c,
MenuKeysDetection.c, PablI18nLib.c, OemPlatformLib*.c, FrameBufferSerialPortLib.c)
into a native worker binary and serves an interactive Web UI (plus headless CLI).
"""

from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import webbrowser
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple
from urllib.parse import parse_qs, urlparse

from PIL import Image

SIM_DIR = Path(__file__).resolve().parent
REPO_ROOT = SIM_DIR.parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
SRC_OVERLAY = REPO_ROOT / "src_overlay"
SHIM_DIR = SIM_DIR / "shim"
BUILD_DIR = SIM_DIR / "build"
GEN_INCLUDE_DIR = BUILD_DIR / "gen_include"
GEN_VERSION_HEADER = GEN_INCLUDE_DIR / "FastbootVersionInfo.h"
WEB_DIR = SIM_DIR / "web"
DEFAULT_LOCAL_CONFIG_PATH = SIM_DIR / "sim_config.local.json"
SPLASH_CACHE_DIR = BUILD_DIR / "splash"

sys.path.insert(0, str(SCRIPTS_DIR))
sys.path.insert(0, str(SIM_DIR))
import device_config  # noqa: E402
import imagefv_extract  # noqa: E402

WORKER_BIN = BUILD_DIR / ("pabl_ui_sim_worker.exe" if os.name == "nt" else "pabl_ui_sim_worker")

C_SOURCES = [
    SHIM_DIR / "sim_core.c",
    SHIM_DIR / "sim_oem_lenovo.c",
    SHIM_DIR / "sim_oem_xiaomi.c",
    SHIM_DIR / "sim_oem_null.c",
    SHIM_DIR / "sim_oem_dispatch.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "BootLib" / "DrawUI.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "BootLib" / "FastbootMenu.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "BootLib" / "UnlockMenu.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "BootLib" / "MenuKeysDetection.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "PablI18nLib" / "PablI18nLib.c",
    SRC_OVERLAY / "Platforms" / "AndromedaPkg" / "Library" / "FrameBufferSerialPortLib" / "FrameBufferSerialPortLib.c",
]

INCLUDE_DIRS = [
    SHIM_DIR / "include",
    GEN_INCLUDE_DIR,
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Include",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "BootLib",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "PablI18nLib",
    SRC_OVERLAY / "Platforms" / "AndromedaPkg" / "Include",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "OemPlatformLib",
]

WATCHED_HEADERS = [
    *(SHIM_DIR / "include").rglob("*.h"),
    *(SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Include").rglob("*.h"),
    GEN_VERSION_HEADER,
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "PablI18nLib" / "PablI18nData.h",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "OemPlatformLib" / "OemPlatformLibLenovo.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "OemPlatformLib" / "OemPlatformLibXiaomi.c",
    SRC_OVERLAY / "Platforms" / "QcomModulePkg" / "Library" / "OemPlatformLib" / "OemPlatformLibNull.c",
]

VALID_SCENE_MODES = ("fastboot", "license_terms", "fastboot_declined", "boot_executing", "boot_update", "boot_clean")
VALID_SPLASH_SOURCES = ("auto", "custom", "none")

SYNC_KEYS_BOOL = (
    "has_oemowninfo",
    "has_rpmb_region",
    "has_boardid_dxe",
    "has_bl_unlock_sn",
    "wifi_only_no_imei",
    "boot_hw_wdog_guard",
    "supports_no_avb",
    "oemowninfo_present",
    "secure_boot",
    "is_unlocked",
    "is_unlock_critical",
    "allow_unlock",
    "screen_log_enabled",
    "update_available",
    "late_night_enabled",
)

SYNC_KEYS_INT = (
    "width",
    "height",
    "export_width",
    "export_height",
    "primary_boot_target",
    "ui_language",
    "update_ver_code",
    "trailing_boot_kb",
    "trailing_boot_hdr_ver",
    "super_parts",
    "battery_mv",
    "battery_req_mv",
    "late_night_hour",
    "late_night_min",
    "terms_elapsed_sec",
)

CONFIG_KEY_ORDER = [
    "scene_mode",
    "oem_library",
    "has_oemowninfo",
    "has_rpmb_region",
    "has_boardid_dxe",
    "has_bl_unlock_sn",
    "wifi_only_no_imei",
    "boot_hw_wdog_guard",
    "supports_no_avb",
    "banner_model",
    "abl_product",
    "hw_platform",
    "root_device_type",
    "serial_no",
    "psn",
    "build_display_id",
    "oemowninfo_present",
    "secure_boot",
    "is_unlocked",
    "is_unlock_critical",
    "allow_unlock",
    "device_info_source",
    "current_slot",
    "primary_boot_target",
    "ui_language",
    "screen_log_enabled",
    "update_available",
    "update_ver_name",
    "update_ver_code",
    "rpmb_region_mode",
    "oemowninfo_country_mode",
    "trailing_boot_state",
    "trailing_boot_kb",
    "trailing_boot_hdr_ver",
    "trailing_boot_oem_key",
    "trailing_boot_oem_src",
    "super_state",
    "super_parts",
    "super_vab_status",
    "super_reason",
    "battery_mode",
    "battery_mv",
    "battery_req_mv",
    "late_night_enabled",
    "late_night_hour",
    "late_night_min",
    "terms_elapsed_sec",
]


def find_c_compiler() -> str:
    candidates = [
        shutil.which("gcc"),
        shutil.which("clang"),
        "D:/mingw64/bin/gcc.exe",
        "C:/mingw64/bin/gcc.exe",
        "C:/msys64/mingw64/bin/gcc.exe",
        "C:/msys64/ucrt64/bin/gcc.exe",
    ]
    for cand in candidates:
        if cand and Path(cand).is_file():
            return str(cand)
    raise FileNotFoundError(
        "No C compiler found (tried gcc/clang on PATH and common MinGW64 locations)."
    )


def ensure_version_header() -> Path:
    GEN_INCLUDE_DIR.mkdir(parents=True, exist_ok=True)
    version_file = REPO_ROOT / "VERSION"
    ver_name = "v0.0.0-dev"
    if version_file.is_file():
        raw_name = version_file.read_text(encoding="utf-8", errors="ignore").strip()
        if raw_name:
            ver_name = raw_name

    ver_code = "0"
    git_sha = "unknown"
    try:
        cnt = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-list", "--count", "HEAD"],
            capture_output=True,
            text=True,
            timeout=5,
        )
        if cnt.returncode == 0 and cnt.stdout.strip().isdigit():
            ver_code = cnt.stdout.strip()
        sha = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "--short", "HEAD"],
            capture_output=True,
            text=True,
            timeout=5,
        )
        if sha.returncode == 0 and sha.stdout.strip():
            git_sha = sha.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        pass

    build_date = datetime.now().strftime("%Y-%m-%d")
    ver_str = f"{ver_name} (#{ver_code}, {git_sha}, {build_date})"
    content = (
        "/* Auto-generated by tools/fastboot_ui_sim/sim_server.py - DO NOT EDIT BY HAND */\n"
        "#ifndef __FASTBOOT_VERSION_INFO_H__\n"
        "#define __FASTBOOT_VERSION_INFO_H__\n"
        "\n"
        f"#define PABL_FB_VERSION_CODE     {ver_code}U\n"
        f'#define PABL_FB_VERSION_CODE_STR "{ver_code}"\n'
        f'#define PABL_FB_VERSION_NAME     "{ver_name}"\n'
        f'#define PABL_FB_GIT_SHA1         "{git_sha}"\n'
        f'#define PABL_FB_BUILD_DATE       "{build_date}"\n'
        f'#define PABL_FB_VERSION_STR      "{ver_str}"\n'
        "\n"
        "#endif /* __FASTBOOT_VERSION_INFO_H__ */\n"
    )
    if not GEN_VERSION_HEADER.is_file() or GEN_VERSION_HEADER.read_text(encoding="ascii", errors="ignore") != content:
        GEN_VERSION_HEADER.write_text(content, encoding="ascii", newline="\n")
    return GEN_VERSION_HEADER


def ensure_worker_built(force: bool = False) -> Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    ensure_version_header()
    need_build = force or not WORKER_BIN.is_file()
    if not need_build:
        bin_mtime = WORKER_BIN.stat().st_mtime
        for src in list(C_SOURCES) + list(WATCHED_HEADERS):
            if src.is_file() and src.stat().st_mtime > bin_mtime:
                need_build = True
                break

    if not need_build:
        return WORKER_BIN

    cc = find_c_compiler()
    cmd: List[str] = [
        cc,
        "-std=c11",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Wno-unused-function",
        "-Wno-unused-variable",
        "-Wno-unused-parameter",
        "-DUSE_SCREEN_FOR_SERIAL_OUTPUT=1",
    ]
    if os.name != "nt":
        cmd.append("-fshort-wchar")
    for inc in INCLUDE_DIRS:
        cmd.extend(["-I", str(inc)])
    for src in C_SOURCES:
        cmd.append(str(src))
    cmd.extend(["-o", str(WORKER_BIN)])

    print(f"[sim] Compiling native worker with {cc} -> {WORKER_BIN}")
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(
            f"Native worker build failed (rc={proc.returncode}):\n{proc.stdout}\n{proc.stderr}"
        )
    if proc.stderr.strip():
        print(proc.stderr.strip())
    return WORKER_BIN


def load_presets() -> Dict[str, Dict[str, Any]]:
    presets: Dict[str, Dict[str, Any]] = {}
    for spec in device_config.list_device_specs():
        raw = device_config.load_device_spec(spec)
        verify = raw.get("verify") or {}
        oem = raw.get("oem_profile") or {}
        res = verify.get("expected_resolution") or [1440, 3200]
        presets[spec] = {
            "spec": spec,
            "label": f"{spec} ({raw.get('product_tag', '')} {res[0]}x{res[1]})",
            "width": int(res[0]),
            "height": int(res[1]),
            "oem_library": str(oem.get("library", "null")),
            "has_oemowninfo": bool(oem.get("has_oemowninfo", False)),
            "has_rpmb_region": bool(oem.get("has_rpmb_region", False)),
            "has_boardid_dxe": bool(oem.get("has_boardid_dxe", False)),
            "has_bl_unlock_sn": bool(oem.get("has_bl_unlock_sn", False)),
            "wifi_only_no_imei": bool(oem.get("wifi_only_no_imei", False)),
            "boot_hw_wdog_guard": bool(oem.get("boot_hw_wdog_guard", False)),
            "supports_no_avb": bool(oem.get("supports_no_avb", True)),
            "banner_model": str(verify.get("banner_model") or raw.get("device")),
            "abl_product": str(verify.get("abl_product") or raw.get("device")),
        }
    return presets


def default_config(presets: Dict[str, Dict[str, Any]], device_spec: Optional[str] = None) -> Dict[str, Any]:
    chosen = None
    if device_spec and device_spec in presets:
        chosen = presets[device_spec]
    elif "sm8750/lenovo-tb522" in presets:
        chosen = presets["sm8750/lenovo-tb522"]
    elif presets:
        chosen = next(iter(presets.values()))

    cfg: Dict[str, Any] = {
        "preset": chosen["spec"] if chosen else "custom",
        "width": chosen["width"] if chosen else 3840,
        "height": chosen["height"] if chosen else 2560,
        "oem_library": chosen["oem_library"] if chosen else "lenovo",
        "has_oemowninfo": chosen["has_oemowninfo"] if chosen else True,
        "has_rpmb_region": chosen["has_rpmb_region"] if chosen else True,
        "has_boardid_dxe": chosen["has_boardid_dxe"] if chosen else True,
        "has_bl_unlock_sn": chosen["has_bl_unlock_sn"] if chosen else True,
        "wifi_only_no_imei": chosen["wifi_only_no_imei"] if chosen else True,
        "boot_hw_wdog_guard": chosen["boot_hw_wdog_guard"] if chosen else False,
        "supports_no_avb": chosen["supports_no_avb"] if chosen else True,
        "avb2_mode": (not chosen["supports_no_avb"]) if chosen else False,
        "banner_model": chosen["banner_model"] if chosen else "TB522FU",
        "abl_product": chosen["abl_product"] if chosen else "mojito",
        "hw_platform": "QRD",
        "root_device_type": "UFS",
        "serial_no": "DEMO00001234",
        "psn": "DEMOPSN0001",
        "build_display_id": "DEMO_OS_2.0_USER",
        "oemowninfo_present": True,
        "secure_boot": False,
        "is_unlocked": True,
        "is_unlock_critical": False,
        "allow_unlock": True,
        "device_info_source": "rpmb",
        "current_slot": "_a",
        "primary_boot_target": 0,
        "ui_language": 0,
        "screen_log_enabled": True,
        "update_available": False,
        "update_ver_name": "v2.1.0",
        "update_ver_code": 999,
        "rpmb_region_mode": "PRC",
        "oemowninfo_country_mode": "CNXX",
        "trailing_boot_state": "present",
        "trailing_boot_kb": 34816,
        "trailing_boot_hdr_ver": 4,
        "trailing_boot_oem_key": "match",
        "trailing_boot_oem_src": "vendor_boot",
        "super_state": "healthy",
        "super_parts": 12,
        "super_vab_status": "snapshotted",
        "super_reason": "metadata corrupt",
        "battery_mode": "flash_ok",
        "battery_mv": 4180,
        "battery_req_mv": 3600,
        "late_night_enabled": False,
        "late_night_hour": 2,
        "late_night_min": 30,
        "terms_elapsed_sec": 0,
        "scene_mode": "fastboot",
        "boot_splash_source": "auto",
        "boot_splash_imagefv": "",
        "boot_splash_asset": "main_logo1.bmp",
        "export_width": 0,
        "export_height": 0,
    }
    return cfg


def coerce_config_value(key: str, val: Any) -> Any:
    if key in SYNC_KEYS_BOOL:
        if isinstance(val, str):
            return val.strip().lower() in ("1", "true", "yes", "on")
        return bool(val)
    if key in SYNC_KEYS_INT:
        if isinstance(val, str):
            return int(val.strip(), 0)
        return int(val)
    sval = str(val)
    if key == "scene_mode" and sval not in VALID_SCENE_MODES:
        return "fastboot"
    if key == "boot_splash_source" and sval not in VALID_SPLASH_SOURCES:
        return "auto"
    return sval


def merge_saved_config(
    presets: Dict[str, Dict[str, Any]],
    saved: Dict[str, Any],
    explicit_device: Optional[str] = None,
) -> Dict[str, Any]:
    saved_preset = saved.get("preset")
    base_device = explicit_device if explicit_device else (
        str(saved_preset) if isinstance(saved_preset, str) and saved_preset in presets else None
    )
    cfg = default_config(presets, base_device)
    for key, val in saved.items():
        if key in cfg or key == "preset":
            try:
                cfg[key] = coerce_config_value(key, val)
            except (TypeError, ValueError):
                continue
    return cfg


def load_local_config(
    path: Path,
    presets: Dict[str, Dict[str, Any]],
    explicit_device: Optional[str] = None,
) -> Tuple[Dict[str, Any], bool]:
    if not path.is_file():
        return default_config(presets, explicit_device), False
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(raw, dict):
            raise ValueError("Root JSON must be an object")
    except Exception as exc:
        print(
            f"[sim] Warning: failed to parse local config {path}: {exc}; using defaults",
            file=sys.stderr,
        )
        return default_config(presets, explicit_device), False
    return merge_saved_config(presets, raw, explicit_device=explicit_device), True


def save_local_config(path: Path, cfg: Dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    payload = {"_schema_version": 2, **cfg}
    tmp_path = path.with_suffix(path.suffix + ".tmp")
    text = json.dumps(payload, ensure_ascii=False, indent=2) + "\n"
    tmp_path.write_text(text, encoding="utf-8", newline="\n")
    os.replace(tmp_path, path)


class SimulatorSession:
    def __init__(
        self,
        initial_cfg: Dict[str, Any],
        presets: Dict[str, Dict[str, Any]],
        config_path: Optional[Path] = None,
        auto_save: bool = False,
    ) -> None:
        self.lock = threading.Lock()
        self.presets = presets
        self.config: Dict[str, Any] = dict(initial_cfg)
        self.config_path = config_path
        self.auto_save = auto_save
        self.runtime: Dict[str, Any] = {}
        self.fb_image: Optional[Image.Image] = None
        self.png_bytes: bytes = b""
        self.boot_splash_info: Dict[str, Any] = {"loaded": False, "status": "init", "message": ""}
        self._splash_img_cache: Optional[Tuple[Tuple[Any, ...], Optional[Image.Image], Dict[str, Any]]] = None
        self._worker_logo_sig: Optional[Tuple[Any, ...]] = None
        self.worker: Optional[subprocess.Popen[str]] = None
        self.worker_width: int = 0
        self.worker_height: int = 0
        self._tmp_dir = tempfile.TemporaryDirectory(prefix="pabl_ui_sim_")
        self.fb_path = Path(self._tmp_dir.name) / "fb.bgra"
        self.boot_logo_path = Path(self._tmp_dir.name) / "boot_logo.bgra"

        with self.lock:
            self._restart_worker_locked()
            self._apply_config_locked()
            self._persist_config_locked()

    def close(self) -> None:
        with self.lock:
            self._stop_worker_locked()
            self._tmp_dir.cleanup()

    def _stop_worker_locked(self) -> None:
        worker = self.worker
        self.worker = None
        if worker is None:
            return
        try:
            if worker.poll() is None and worker.stdin is not None and not worker.stdin.closed:
                try:
                    worker.stdin.write("QUIT\n")
                    worker.stdin.flush()
                except OSError:
                    pass
            try:
                worker.wait(timeout=2.0)
            except Exception:
                try:
                    worker.kill()
                except OSError:
                    pass
                try:
                    worker.wait(timeout=2.0)
                except OSError:
                    pass
        finally:
            for stream in (worker.stdin, worker.stdout, worker.stderr):
                if stream is None:
                    continue
                try:
                    stream.close()
                except OSError:
                    buf = getattr(stream, "buffer", None)
                    raw = getattr(buf, "raw", None) if buf is not None else None
                    if raw is not None:
                        try:
                            raw.close()
                        except OSError:
                            pass

    def _read_json_line_locked(self) -> Dict[str, Any]:
        assert self.worker is not None and self.worker.stdout is not None
        line = self.worker.stdout.readline()
        if not line:
            stderr_text = self.worker.stderr.read() if self.worker.stderr else ""
            raise RuntimeError(f"Worker exited unexpectedly: {stderr_text}")
        data = json.loads(line)
        if not data.get("ok"):
            raise RuntimeError(data.get("error", "Worker command failed"))
        return data

    def _refresh_png_locked(self, w: int, h: int) -> None:
        raw = self.fb_path.read_bytes()
        expected = w * h * 4
        if len(raw) != expected:
            raise RuntimeError(f"Framebuffer size mismatch: got {len(raw)}, expected {expected}")
        img = Image.frombytes("RGB", (w, h), raw, "raw", "BGRX")
        self.fb_image = img
        buf = io.BytesIO()
        img.save(buf, format="PNG", compress_level=1)
        self.png_bytes = buf.getvalue()

    def _restart_worker_locked(self) -> None:
        self._stop_worker_locked()
        w = max(320, min(4096, int(self.config["width"])))
        h = max(240, min(4096, int(self.config["height"])))
        self.config["width"] = w
        self.config["height"] = h

        popen_kwargs: Dict[str, Any] = {}
        if os.name == "nt":
            popen_kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP

        worker_path = ensure_worker_built()
        self.worker = subprocess.Popen(
            [str(worker_path), "--width", str(w), "--height", str(h), "--fb", str(self.fb_path)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            bufsize=1,
            **popen_kwargs,
        )
        self.worker_width = w
        self.worker_height = h
        self._worker_logo_sig = None
        self.runtime = self._read_json_line_locked()
        self._refresh_png_locked(w, h)

    def _persist_config_locked(self) -> None:
        if self.auto_save and self.config_path is not None:
            save_local_config(self.config_path, self.config)

    def _resolve_custom_path(self, raw_path: str) -> Path:
        p = Path(raw_path.strip())
        if not p.is_absolute():
            p = (REPO_ROOT / p).resolve()
        return p

    def _resolve_boot_splash_locked(self) -> Tuple[Optional[Image.Image], Dict[str, Any]]:
        source_mode = str(self.config.get("boot_splash_source", "auto"))
        oem_lib = str(self.config.get("oem_library", "lenovo"))
        raw_custom = str(self.config.get("boot_splash_imagefv", "")).strip()
        asset_pref = str(self.config.get("boot_splash_asset", "main_logo1.bmp")).strip()

        if source_mode == "none":
            return None, {
                "loaded": False,
                "status": "disabled",
                "source_mode": source_mode,
                "message": "Boot splash disabled (black background)",
                "available_assets": [],
            }

        src_path: Optional[Path] = None
        if source_mode == "custom" or (raw_custom and source_mode != "auto"):
            if not raw_custom:
                return None, {
                    "loaded": False,
                    "status": "missing_path",
                    "source_mode": source_mode,
                    "message": "未填写自定义 imagefv 或图片路径，当前使用黑底",
                    "available_assets": [],
                }
            src_path = self._resolve_custom_path(raw_custom)
            if not src_path.is_file():
                return None, {
                    "loaded": False,
                    "status": "not_found",
                    "source_mode": source_mode,
                    "source_path": str(src_path),
                    "message": f"找不到文件: {src_path}",
                    "available_assets": [],
                }
        else:
            if oem_lib != "lenovo":
                return None, {
                    "loaded": False,
                    "status": "no_firmware",
                    "source_mode": source_mode,
                    "message": f"工作区暂未内置 {oem_lib} 固件 imagefv，可切回联想或手动指定路径",
                    "available_assets": [],
                }
            src_path = imagefv_extract.find_workspace_lenovo_imagefv(REPO_ROOT)
            if src_path is None:
                return None, {
                    "loaded": False,
                    "status": "not_found",
                    "source_mode": source_mode,
                    "message": "未在 TB522_Readback_+2/ 下找到 Lenovo imagefv 镜像",
                    "available_assets": [],
                }

        mtime_ns = src_path.stat().st_mtime_ns
        sig = (str(src_path), mtime_ns, asset_pref.lower(), source_mode)
        if self._splash_img_cache is not None and self._splash_img_cache[0] == sig:
            return self._splash_img_cache[1], self._splash_img_cache[2]

        try:
            key_hash = hashlib.sha256(f"{src_path}|{asset_pref.lower()}".encode("utf-8")).hexdigest()[:12]
            if (
                source_mode == "auto"
                and oem_lib == "lenovo"
                and (not asset_pref or asset_pref.lower() == "main_logo1.bmp")
            ):
                cache_png = SPLASH_CACHE_DIR / "lenovo_main_logo1.png"
            else:
                cache_png = SPLASH_CACHE_DIR / f"splash_{key_hash}.png"
            meta_json = cache_png.with_suffix(".json")

            meta: Optional[Dict[str, Any]] = None
            if (
                cache_png.is_file()
                and meta_json.is_file()
                and cache_png.stat().st_mtime_ns >= mtime_ns
            ):
                try:
                    cached_meta = json.loads(meta_json.read_text(encoding="utf-8"))
                    if (
                        cached_meta.get("source_path") == str(src_path)
                        and cached_meta.get("source_mtime_ns") == mtime_ns
                    ):
                        meta = cached_meta
                except Exception:
                    meta = None

            if meta is None:
                meta = imagefv_extract.extract_boot_splash_png(
                    src_path, cache_png, preferred_name=asset_pref
                )
                meta["source_mtime_ns"] = mtime_ns
                meta_json.write_text(
                    json.dumps(meta, ensure_ascii=False, indent=2) + "\n",
                    encoding="utf-8",
                    newline="\n",
                )

            with Image.open(cache_png) as opened:
                im = opened.convert("RGB")

            info = {
                "loaded": True,
                "status": "ok",
                "source_mode": source_mode,
                "source_path": str(src_path),
                "asset_name": meta["asset_name"],
                "guid": meta["guid"],
                "native_width": meta["native_width"],
                "native_height": meta["native_height"],
                "cache_png": str(cache_png),
                "available_assets": meta.get("available_assets", []),
                "message": f"{meta['asset_name']} ({meta['native_width']}x{meta['native_height']})",
            }
            self._splash_img_cache = (sig, im, info)
            return im, info
        except Exception as exc:
            info = {
                "loaded": False,
                "status": "error",
                "source_mode": source_mode,
                "source_path": str(src_path),
                "message": f"解析/提取 imagefv 失败: {exc}",
                "available_assets": [],
            }
            self._splash_img_cache = (sig, None, info)
            return None, info

    def _sync_boot_logo_to_worker_locked(self) -> None:
        assert self.worker is not None and self.worker.stdin is not None
        im, info = self._resolve_boot_splash_locked()
        w = self.worker_width
        h = self.worker_height

        if im is None:
            self.boot_splash_info = info
            if self._worker_logo_sig != ("clear", w, h):
                self.worker.stdin.write("BOOTLOGO_CLEAR\n")
                self._worker_logo_sig = ("clear", w, h)
            return

        logo_sig = (
            "img",
            info.get("source_path"),
            info.get("asset_name"),
            info.get("native_width"),
            info.get("native_height"),
            info.get("cache_png"),
            w,
            h,
        )
        scaled = (im.width != w) or (im.height != h)
        info_with_scale = dict(info)
        info_with_scale["scaled_to_fit"] = scaled
        if scaled:
            info_with_scale["message"] = (
                f"{info['asset_name']} ({info['native_width']}x{info['native_height']} -> {w}x{h} 居中适配)"
            )
        self.boot_splash_info = info_with_scale

        if self._worker_logo_sig != logo_sig:
            if not scaled:
                canvas = im
            else:
                scale = min(w / im.width, h / im.height)
                nw = max(1, int(round(im.width * scale)))
                nh = max(1, int(round(im.height * scale)))
                resized = im.resize((nw, nh), Image.Resampling.LANCZOS)
                canvas = Image.new("RGB", (w, h), (0, 0, 0))
                canvas.paste(resized, ((w - nw) // 2, (h - nh) // 2))
            self.boot_logo_path.write_bytes(canvas.tobytes("raw", "BGRX"))
            self.worker.stdin.write(f"BOOTLOGO {self.boot_logo_path}\n")
            self._worker_logo_sig = logo_sig

    def _send_cmd_locked(self, cmd: str) -> Dict[str, Any]:
        if self.worker is None or self.worker.poll() is not None:
            self._restart_worker_locked()
        assert self.worker is not None and self.worker.stdin is not None
        self.worker.stdin.write(cmd + "\n")
        self.worker.stdin.flush()
        self.runtime = self._read_json_line_locked()
        self._sync_config_from_runtime_locked()
        self._refresh_png_locked(self.worker_width, self.worker_height)
        return self.runtime

    def _sync_config_from_runtime_locked(self) -> None:
        rt = self.runtime
        if not rt:
            return
        self.config["ui_language"] = int(rt.get("ui_language", self.config["ui_language"]))
        self.config["primary_boot_target"] = int(rt.get("primary_boot_target", self.config["primary_boot_target"]))
        self.config["is_unlocked"] = bool(rt.get("is_unlocked", self.config["is_unlocked"]))
        self.config["is_unlock_critical"] = bool(rt.get("is_unlock_critical", self.config["is_unlock_critical"]))
        self.config["allow_unlock"] = bool(rt.get("allow_unlock", self.config["allow_unlock"]))
        self.config["screen_log_enabled"] = bool(rt.get("screen_log_enabled", self.config["screen_log_enabled"]))
        if rt.get("rpmb_region"):
            self.config["rpmb_region_mode"] = str(rt["rpmb_region"])

    def _apply_config_locked(self) -> None:
        assert self.worker is not None and self.worker.stdin is not None
        self._sync_boot_logo_to_worker_locked()
        for key in CONFIG_KEY_ORDER:
            val = self.config[key]
            if key in SYNC_KEYS_BOOL:
                sval = "1" if bool(val) else "0"
            else:
                sval = str(val).replace("\r", " ").replace("\n", " ")
            self.worker.stdin.write(f"SET {key} {sval}\n")
        self.worker.stdin.flush()
        self._send_cmd_locked("APPLY")

    def _snapshot_locked(self) -> Dict[str, Any]:
        return {
            "config": dict(self.config),
            "runtime": dict(self.runtime),
            "boot_splash": dict(self.boot_splash_info),
            "config_persistence": {
                "enabled": bool(self.auto_save and self.config_path is not None),
                "path": str(self.config_path) if self.config_path is not None else "",
            },
        }

    def get_snapshot(self) -> Dict[str, Any]:
        with self.lock:
            return self._snapshot_locked()

    def apply_config(self, patch: Dict[str, Any]) -> Dict[str, Any]:
        with self.lock:
            preset_spec = patch.get("preset")
            if preset_spec and preset_spec != self.config.get("preset") and preset_spec in self.presets:
                p = self.presets[preset_spec]
                for k in (
                    "width",
                    "height",
                    "oem_library",
                    "has_oemowninfo",
                    "has_rpmb_region",
                    "has_boardid_dxe",
                    "has_bl_unlock_sn",
                    "wifi_only_no_imei",
                    "boot_hw_wdog_guard",
                    "banner_model",
                    "abl_product",
                ):
                    if k not in patch:
                        self.config[k] = p[k]
                self.config["preset"] = preset_spec

            for key, val in patch.items():
                if key in self.config or key == "preset":
                    self.config[key] = coerce_config_value(key, val)

            need_restart = (
                int(self.config["width"]) != self.worker_width
                or int(self.config["height"]) != self.worker_height
            )
            if need_restart:
                self._restart_worker_locked()
            self._apply_config_locked()
            self._persist_config_locked()
            return self._snapshot_locked()

    def reset_config(self, preset_spec: Optional[str] = None) -> Dict[str, Any]:
        with self.lock:
            target_preset = preset_spec or str(self.config.get("preset") or "")
            if target_preset not in self.presets:
                target_preset = "sm8750/lenovo-tb522" if "sm8750/lenovo-tb522" in self.presets else None
            self.config = default_config(self.presets, target_preset)
            need_restart = (
                int(self.config["width"]) != self.worker_width
                or int(self.config["height"]) != self.worker_height
            )
            if need_restart:
                self._restart_worker_locked()
            self._apply_config_locked()
            self._persist_config_locked()
            return self._snapshot_locked()

    def send_key(self, key: str) -> Dict[str, Any]:
        norm = key.strip().upper()
        with self.lock:
            if norm == "RESET":
                self._send_cmd_locked("RESET")
            elif norm in ("UP", "DOWN", "ENTER", "WAIT10"):
                self._send_cmd_locked(f"KEY {norm}")
            else:
                raise ValueError(f"Unsupported key: {key!r}")
            self._persist_config_locked()
            return self._snapshot_locked()

    def inject_log(self, text: str) -> Dict[str, Any]:
        clean = text.replace("\r", " ").replace("\n", " ").strip()
        if not clean:
            raise ValueError("Log text must not be empty")
        with self.lock:
            self._send_cmd_locked(f"LOG {clean}")
            return self._snapshot_locked()

    def get_png(self, export_w: int = 0, export_h: int = 0) -> bytes:
        with self.lock:
            if (export_w <= 0 and export_h <= 0) or self.fb_image is None:
                return self.png_bytes
            nw, nh = self.fb_image.size
            if export_w > 0 and export_h > 0:
                tw = max(1, min(4096, int(export_w)))
                th = max(1, min(4096, int(export_h)))
            elif export_w > 0:
                tw = max(1, min(4096, int(export_w)))
                th = max(1, int(round(nh * (tw / nw))))
            else:
                th = max(1, min(4096, int(export_h)))
                tw = max(1, int(round(nw * (th / nh))))
            if (tw, th) == (nw, nh):
                return self.png_bytes
            resampler = (
                Image.Resampling.LANCZOS
                if (tw < nw or th < nh)
                else Image.Resampling.NEAREST
            )
            resized = self.fb_image.resize((tw, th), resampler)
            buf = io.BytesIO()
            resized.save(buf, format="PNG", compress_level=6)
            return buf.getvalue()


def make_handler(session: SimulatorSession):
    class SimHandler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args: Any) -> None:
            pass

        def _send_json(self, code: int, payload: Any) -> None:
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _read_json_body(self) -> Dict[str, Any]:
            length = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(length) if length > 0 else b"{}"
            return json.loads(raw.decode("utf-8"))

        def do_GET(self) -> None:
            path = self.path.split("?", 1)[0]
            if path == "/" or path == "/index.html":
                html = (WEB_DIR / "index.html").read_bytes()
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(html)))
                self.end_headers()
                self.wfile.write(html)
            elif path == "/api/presets":
                self._send_json(HTTPStatus.OK, {"presets": list(session.presets.values())})
            elif path == "/api/state":
                self._send_json(HTTPStatus.OK, session.get_snapshot())
            elif path == "/api/frame.png":
                qs = parse_qs(urlparse(self.path).query)
                def _parse_dim(key: str) -> int:
                    raw_val = (qs.get(key) or ["0"])[0]
                    try:
                        val = int(raw_val)
                    except ValueError:
                        return 0
                    return val if val > 0 else 0
                png = session.get_png(_parse_dim("w"), _parse_dim("h"))
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "image/png")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(png)))
                self.end_headers()
                self.wfile.write(png)
            else:
                self.send_error(HTTPStatus.NOT_FOUND)

        def do_POST(self) -> None:
            path = self.path.split("?", 1)[0]
            try:
                body = self._read_json_body()
                if path == "/api/config":
                    self._send_json(HTTPStatus.OK, session.apply_config(body))
                elif path == "/api/config/reset":
                    self._send_json(HTTPStatus.OK, session.reset_config(body.get("preset")))
                elif path == "/api/key":
                    self._send_json(HTTPStatus.OK, session.send_key(str(body.get("key", ""))))
                elif path == "/api/log":
                    self._send_json(HTTPStatus.OK, session.inject_log(str(body.get("text", ""))))
                else:
                    self.send_error(HTTPStatus.NOT_FOUND)
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": str(exc)})

    return SimHandler


def parse_set_override(expr: str) -> Tuple[str, Any]:
    if "=" not in expr:
        raise ValueError(f"Expected key=value, got {expr!r}")
    k, v = expr.split("=", 1)
    k = k.strip()
    return k, coerce_config_value(k, v)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="PABL-FB Native-C Fastboot UI Simulator")
    parser.add_argument("--build-only", action="store_true", help="Compile native worker and exit")
    parser.add_argument("--rebuild", action="store_true", help="Force recompile native worker")
    parser.add_argument("--host", default="127.0.0.1", help="HTTP bind host (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8765, help="HTTP port (default: 8765)")
    parser.add_argument("--device", default=None, help="Initial/override device preset")
    parser.add_argument(
        "--config",
        type=Path,
        default=None,
        help="Local config JSON path (default: sim_config.local.json in interactive mode)",
    )
    parser.add_argument("--no-config", action="store_true", help="Disable loading/saving local config")
    parser.add_argument(
        "--scene",
        choices=VALID_SCENE_MODES,
        default=None,
        help="Initial UI scene (fastboot, boot_executing, boot_update, boot_clean)",
    )
    parser.add_argument(
        "--imagefv",
        default=None,
        help="Custom imagefv*.img or BMP/PNG path for boot splash",
    )
    parser.add_argument("--no-browser", action="store_true", help="Do not auto-open browser")
    parser.add_argument("--headless", action="store_true", help="Run headless render and exit")
    parser.add_argument("--width", type=int, default=0, help="Override width")
    parser.add_argument("--height", type=int, default=0, help="Override height")
    parser.add_argument("--export-width", type=int, default=None, help="Export PNG width (0=native)")
    parser.add_argument("--export-height", type=int, default=None, help="Export PNG height (0=native)")
    parser.add_argument("--set", action="append", default=[], help="Override config key=value")
    parser.add_argument("--keys", default="", help="Comma-separated key sequence (UP,DOWN,ENTER,RESET)")
    parser.add_argument("--log", default="", help="Inject a log line into the bottom 1/3 console")
    parser.add_argument("--dump-png", type=Path, default=None, help="Output PNG path in headless mode")
    args = parser.parse_args(argv)

    ensure_worker_built(force=args.rebuild)
    if args.build_only:
        return 0

    presets = load_presets()
    config_path: Optional[Path] = None
    auto_save = False
    if not args.no_config:
        if args.config is not None:
            config_path = args.config
        elif not args.headless:
            config_path = DEFAULT_LOCAL_CONFIG_PATH
        auto_save = (not args.headless) and (config_path is not None)

    loaded_from_disk = False
    if config_path is not None:
        cfg, loaded_from_disk = load_local_config(config_path, presets, explicit_device=args.device)
    else:
        cfg = default_config(presets, args.device)

    patch: Dict[str, Any] = {}
    if args.device is not None and loaded_from_disk:
        patch["preset"] = args.device
    if args.scene is not None:
        patch["scene_mode"] = args.scene
    if args.imagefv is not None:
        patch["boot_splash_source"] = "custom"
        patch["boot_splash_imagefv"] = args.imagefv
    if args.width > 0:
        patch["width"] = args.width
    if args.height > 0:
        patch["height"] = args.height
    if args.export_width is not None:
        patch["export_width"] = max(0, args.export_width)
    if args.export_height is not None:
        patch["export_height"] = max(0, args.export_height)
    for expr in args.set:
        k, v = parse_set_override(expr)
        patch[k] = v

    session = SimulatorSession(cfg, presets, config_path=config_path, auto_save=auto_save)
    try:
        if patch:
            session.apply_config(patch)
        if args.keys:
            for k in [x.strip() for x in args.keys.split(",") if x.strip()]:
                session.send_key(k)
        if args.log:
            session.inject_log(args.log)

        if args.headless:
            snap = session.get_snapshot()
            if args.dump_png:
                ew = int(snap["config"].get("export_width", 0))
                eh = int(snap["config"].get("export_height", 0))
                args.dump_png.parent.mkdir(parents=True, exist_ok=True)
                args.dump_png.write_bytes(session.get_png(ew, eh))
            print(json.dumps(snap, ensure_ascii=False, indent=2))
            return 0

        server = ThreadingHTTPServer((args.host, args.port), make_handler(session))
        actual_port = server.server_address[1]
        url = f"http://{args.host}:{actual_port}/"
        print(f"[sim] Fastboot UI Simulator running at {url}")
        if config_path is not None:
            status_tag = "loaded & auto-saving" if loaded_from_disk else "created & auto-saving"
            print(f"[sim] Local config ({status_tag}): {config_path}")
        else:
            print("[sim] Local config persistence disabled (--no-config)")
        print("[sim] Controls: ArrowUp = Vol+, ArrowDown = Vol-, Enter = Power")
        if not args.no_browser:
            webbrowser.open(url)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            print("\n[sim] Shutting down...")
        finally:
            server.server_close()
        return 0
    finally:
        session.close()


if __name__ == "__main__":
    raise SystemExit(main())
