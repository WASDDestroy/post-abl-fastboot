#!/usr/bin/env python3
"""Load and validate per-device JSON profiles under config/devices/<soc>/<device>.json."""

from __future__ import annotations

import argparse
import json
import re
import shlex
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEVICES_DIR = ROOT / "config" / "devices"

BOOTIMG_V4_CMDLINE_MAX_BYTES = 1535
DEVICE_SPEC_RE = re.compile(r"^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$")
SAFE_ALIAS_RE = re.compile(r"^[A-Za-z0-9._+/ -]+$")

REQUIRED_TOP_KEYS = (
    "soc",
    "silicon",
    "device",
    "product_tag",
    "package",
    "platform_build_script",
    "fd_filename",
    "bootshim",
    "bootimg",
    "oem_profile",
    "verify",
    "release",
)


def parse_int(val: int | str) -> int:
    if isinstance(val, int) and not isinstance(val, bool):
        return val
    if isinstance(val, str):
        return int(val.strip(), 0)
    raise ValueError(f"Expected int or numeric string, got {val!r}")


def list_device_specs(*, include_analysis: bool = False, include_experimental: bool = False) -> list[str]:
    if not DEVICES_DIR.is_dir():
        return []
    specs: list[str] = []
    for soc_dir in sorted(DEVICES_DIR.iterdir(), key=lambda p: p.name):
        if not soc_dir.is_dir():
            continue
        for cfg_path in sorted(soc_dir.glob("*.json"), key=lambda p: p.name):
            cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
            # Keep extraction-only profiles out of build matrices and release jobs.
            if not include_analysis and cfg.get("analysis_only"):
                continue
            # Keep experimental profiles out of default matrices.
            if not include_experimental and cfg.get("experimental"):
                continue
            specs.append(f"{soc_dir.name}/{cfg_path.stem}")
    return specs


def load_device_config(soc: str, device: str) -> dict:
    cfg_path = DEVICES_DIR / soc / f"{device}.json"
    if not cfg_path.is_file():
        available = ", ".join(list_device_specs()) or "<none>"
        raise FileNotFoundError(
            f"Device profile not found: {cfg_path} (available: {available})"
        )
    data = json.loads(cfg_path.read_text(encoding="utf-8"))
    missing = [k for k in REQUIRED_TOP_KEYS if k not in data]
    if missing:
        raise ValueError(f"{cfg_path}: missing required keys {missing}")
    if data["soc"] != soc or data["device"] != device:
        raise ValueError(
            f"{cfg_path}: soc/device mismatch ({data['soc']}/{data['device']} != {soc}/{device})"
        )
    data["_config_path"] = str(cfg_path)
    return data


def load_device_spec(spec: str) -> dict:
    parts = [p for p in spec.strip().split("/") if p]
    if len(parts) != 2:
        raise ValueError(
            f"Invalid device spec {spec!r}; expected '<soc>/<device>' (e.g. 'sm8750/lenovo-tb522')"
        )
    return load_device_config(parts[0], parts[1])


def build_bootimg_device_cmdline(cfg: dict) -> str:
    device_spec = f"{cfg['soc']}/{cfg['device']}"
    if not DEVICE_SPEC_RE.match(device_spec):
        raise ValueError(f"Invalid device_spec for bootimg cmdline: {device_spec!r}")

    encoded_aliases: list[str] = []
    seen_lower: set[str] = set()
    raw_candidates = list(cfg.get("aliases") or []) + [cfg["device"]]
    for item in raw_candidates:
        text = str(item).strip()
        if not text:
            continue
        if not SAFE_ALIAS_RE.match(text):
            raise ValueError(f"Unsupported characters in device alias {text!r} for {device_spec}")
        low = text.lower()
        if low in seen_lower:
            continue
        seen_lower.add(low)
        encoded_aliases.append(text.replace(" ", "%20"))

    tokens = [f"pabl_fb.device={device_spec}"]
    if encoded_aliases:
        tokens.append("pabl_fb.aliases=" + ",".join(encoded_aliases))
    cmdline = " ".join(tokens)
    if len(cmdline.encode("ascii")) > BOOTIMG_V4_CMDLINE_MAX_BYTES:
        raise ValueError(
            f"Generated bootimg cmdline exceeds {BOOTIMG_V4_CMDLINE_MAX_BYTES} bytes for {device_spec}"
        )
    return cmdline


def emit_shell_env(cfg: dict) -> str:
    if cfg.get("analysis_only"):
        raise ValueError(f"{cfg['soc']}/{cfg['device']} is for offline extraction only. Build disabled.")
    bootshim = cfg["bootshim"]
    bootimg = cfg["bootimg"]
    release = cfg["release"]
    interm_dtb = bootimg.get("intermediate_dtb") or {}
    fw_extract = cfg.get("firmware_extract") or {}
    extra_submods = " ".join(cfg.get("extra_submodules") or [])
    device_spec = f"{cfg['soc']}/{cfg['device']}"
    bootimg_cmdline = build_bootimg_device_cmdline(cfg)

    env_map = {
        "CFG_SOC": cfg["soc"],
        "CFG_SILICON": cfg["silicon"],
        "CFG_DEVICE": cfg["device"],
        "CFG_DEVICE_SPEC": device_spec,
        "CFG_PRODUCT_TAG": cfg["product_tag"],
        "CFG_PACKAGE": cfg["package"],
        "CFG_PLATFORM_BUILD": cfg["platform_build_script"],
        "CFG_FD_FILENAME": cfg["fd_filename"],
        "CFG_SILICON_SEED_FROM": cfg.get("silicon_seed_from") or "",
        "CFG_EXTRA_SUBMODULES": extra_submods,
        "CFG_BOOTSHIM_MODE": bootshim.get("mode", "default"),
        "CFG_BOOTSHIM_BASE": str(bootshim["uefi_base"]),
        "CFG_BOOTSHIM_SIZE": str(bootshim["uefi_size"]),
        "CFG_BOOTSHIM_SRC": bootshim.get("custom_src") or "",
        "CFG_BOOTIMG_HV": str(parse_int(bootimg["header_version"])),
        "CFG_BOOTIMG_PAGESIZE": str(parse_int(bootimg.get("pagesize", 4096))),
        "CFG_BOOTIMG_OS_VER": str(bootimg.get("os_version", "13.0.0")),
        "CFG_BOOTIMG_OS_PATCH": str(bootimg.get("os_patch_level", "2023-04-01")),
        "CFG_BOOTIMG_CMDLINE": bootimg_cmdline,
        "CFG_BOOTIMG_PAYLOAD_MODE": bootimg.get("payload_mode", "postbuild_bootpayload"),
        "CFG_BOOTIMG_APPEND_DTB": bootimg.get("append_dtb") or "",
        "CFG_OUTPUT_IMG": bootimg["output_image_name"],
        "CFG_INTERM_FD": bootimg["intermediate_fd_name"],
        "CFG_INTERM_DTB_SRC": interm_dtb.get("src") or "",
        "CFG_INTERM_DTB_DST": interm_dtb.get("dst") or "",
        "CFG_RELEASE_GEN_UPDATE_JSON": "1" if release.get("generate_update_json", False) else "0",
        "CFG_NEEDS_FW_EXTRACT": "1" if bool(fw_extract) else "0",
        "CFG_FW_BASELINE": str(fw_extract.get("baseline_version") or ""),
    }
    return "\n".join(f"{k}={shlex.quote(v)}" for k, v in env_map.items())


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Inspect or export device build profiles.")
    parser.add_argument("--list", action="store_true", help="List available <soc>/<device> profiles")
    parser.add_argument("--include-experimental", action="store_true", help="Include experimental local-only profiles in --list")
    parser.add_argument("--device", default="", help="Device spec '<soc>/<device>'")
    parser.add_argument("--shell-env", action="store_true", help="Print shell-eval-safe CFG_* assignments")
    args = parser.parse_args(argv)

    if args.list:
        for spec in list_device_specs(include_experimental=args.include_experimental):
            print(spec)
        return 0

    if not args.device:
        parser.error("Provide --list or --device <soc>/<device>")

    cfg = load_device_spec(args.device)
    if args.shell_env:
        try:
            print(emit_shell_env(cfg))
        except ValueError as exc:
            parser.error(str(exc))
    else:
        print(json.dumps(cfg, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
