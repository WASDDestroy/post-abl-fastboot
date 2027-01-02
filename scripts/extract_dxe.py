#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Unified declarative DXE extractor, patcher, and cloud seed exporter for PABL-FB.

Driven entirely by:
- Per-device profile: config/devices/<soc>/<device>.json (firmware_extract + verify)
- Shared Qualcomm DXE GUID catalog: config/devices/qcom_dxe_guids.json
- Tracked device module/raw manifests: src_overlay/Platforms/<Pkg>/Device/<device>/{DXE.dsc.inc,DXE.inc}

Supports extracting from:
1. Full stock Fastboot/Factory ROM archives (.tgz / .tar.* / .zip) without unpacking super.img;
2. Remote HTTP(S) or local Android A/B OTA payload packages (payload.bin or OTA .zip containing
   uncompressed payload.bin), streaming only uefi + sparse vendor_boot DTB via HTTP Range requests;
3. Unpacked ROM folders or 9008 partition readback folders (e.g. uefi_a/b.img + vendor_boot_a/b.img,
   automatically stripping pure-zero partition tail padding beyond the ELF64 segment end);
4. Minimal unpatched cloud seed bundles (uefi.elf + stock_dtb.dtb) exported via --export-seed.

Enforces single-baseline Fail-Fast verification (input SHA-256, target DTB SHA-256, PE .reloc
zero-collision check, post-patch .efi SHA-256, and exact RawFiles manifest match) with zero
cross-version heuristic offset guessing.
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import json
import lzma
import re
import shutil
import struct
import sys
import tarfile
import tempfile
import uuid
from dataclasses import dataclass
from hashlib import sha256
import os
import subprocess
from pathlib import Path, PurePosixPath
from typing import Any, Callable

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import device_config  # noqa: E402
import firmware_archive  # noqa: E402
import payload_extract  # noqa: E402

QCOM_DXE_GUIDS_PATH = ROOT / "config" / "devices" / "qcom_dxe_guids.json"
STAMP_FILENAME = ".extract_stamp.json"

LZMA_CUSTOM_DECOMPRESS_GUID = "ee4e5898-3914-4259-9d6e-dc7bd79403cf"
GZIP_CUSTOM_DECOMPRESS_GUID = "1d301fe9-be79-4353-91c2-d23bc959ae0c"
UEFIPLAT_CFG_GUID = "dde58710-41cd-4306-dbfb-3fa90bb1d2dd"

SMALL_ARCHIVE_THRESHOLD_BYTES = 64 * 1024 * 1024

UEFI_CANDIDATES: tuple[str, ...] = (
    "uefi.elf",
    "uefi.img",
    "uefi_a.img",
    "uefi_b.img",
    "uefi_a.elf",
    "uefi_b.elf",
)
STOCK_DTB_CANDIDATES: tuple[str, ...] = ("stock_dtb.dtb",)
VENDOR_BOOT_CANDIDATES: tuple[str, ...] = (
    "vendor_boot.img",
    "vendor_boot_a.img",
    "vendor_boot_b.img",
)
PAIRED_ROM_CANDIDATES: tuple[tuple[str, str], ...] = (
    ("uefi.elf", "vendor_boot.img"),
    ("uefi.img", "vendor_boot.img"),
    ("uefi_a.img", "vendor_boot_a.img"),
    ("uefi_b.img", "vendor_boot_b.img"),
    ("uefi_a.elf", "vendor_boot_a.img"),
    ("uefi_b.elf", "vendor_boot_b.img"),
)

FTYPES = {
    0x01: "RAW",
    0x02: "FREEFORM",
    0x03: "SEC",
    0x04: "PEI_CORE",
    0x05: "DXE_CORE",
    0x06: "PEIM",
    0x07: "DRIVER",
    0x08: "COMBINED_PEIM_DRIVER",
    0x09: "APPLICATION",
    0x0A: "MM",
    0x0B: "FV_IMAGE",
    0xF0: "PAD",
}

DSC_BIN_INF_RE = re.compile(
    r"^\$\(PACKAGE_NAME\)/Device/\$\(TARGET_DEVICE\)/Binaries/(\S+\.inf)$"
)
FDF_BIN_INF_RE = re.compile(
    r"^INF\s+\$\(PACKAGE_NAME\)/Device/\$\(TARGET_DEVICE\)/Binaries/(\S+\.inf)$"
)
FDF_FREEFORM_RE = re.compile(
    r"FILE\s+FREEFORM\s*=\s*([0-9A-Fa-f-]{36})\s*\{\s*"
    r'SECTION\s+UI\s*=\s*"([^"]+)"\s*'
    r"SECTION\s+RAW\s*=\s*\$\(PACKAGE_NAME\)/Device/\$\(TARGET_DEVICE\)/Binaries/RawFiles/(\S+)\s*"
    r"\}",
    re.MULTILINE,
)


class BaselineMismatchError(RuntimeError):
    """Raised when supplied firmware or extracted outputs do not match the locked device baseline."""


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def normalize_guid(guid_str: str) -> str:
    return str(uuid.UUID(guid_str.strip())).lower()


def load_qcom_guid_catalog() -> dict:
    if not QCOM_DXE_GUIDS_PATH.is_file():
        raise FileNotFoundError(f"Missing shared DXE GUID catalog: {QCOM_DXE_GUIDS_PATH}")
    return json.loads(QCOM_DXE_GUIDS_PATH.read_text(encoding="utf-8"))


def resolve_driver_guid(
    rel_inf: str,
    drv_dir: str,
    cfg: dict,
    catalog: dict,
) -> str:
    ext_guids = ((cfg.get("firmware_extract") or {}).get("dxe_guids")) or {}
    by_soc = (catalog.get("by_soc") or {}).get(cfg["soc"]) or {}
    by_pkg = (catalog.get("by_package") or {}).get(cfg["package"]) or {}
    defaults = catalog.get("default") or {}

    for layer in (ext_guids, by_soc, by_pkg, defaults):
        if rel_inf in layer:
            return normalize_guid(layer[rel_inf])
        if drv_dir in layer:
            return normalize_guid(layer[drv_dir])

    raise ValueError(
        f"No FILE_GUID mapping found for binary driver '{rel_inf}' (driver dir '{drv_dir}') "
        f"in {cfg['_config_path']} (firmware_extract.dxe_guids) or {QCOM_DXE_GUIDS_PATH}"
    )


def resolve_intermediate_dtb_relpath(cfg: dict) -> str | None:
    interm_dtb = (cfg.get("bootimg") or {}).get("intermediate_dtb")
    if not interm_dtb or not interm_dtb.get("src"):
        return None
    src_str = str(interm_dtb["src"]).strip()
    prefix = f"Platforms/{cfg['package']}/Device/{cfg['device']}/"
    if not src_str.startswith(prefix):
        raise ValueError(
            f"{cfg['_config_path']}: bootimg.intermediate_dtb.src ({src_str!r}) "
            f"must reside under {prefix!r}"
        )
    return src_str[len(prefix) :]


def load_device_overlay_manifest(cfg: dict, catalog: dict) -> dict:
    """Parse tracked DXE.dsc.inc and DXE.inc as the single source of truth for device components."""
    dev_dir = ROOT / "src_overlay" / "Platforms" / cfg["package"] / "Device" / cfg["device"]
    dsc_path = dev_dir / "DXE.dsc.inc"
    fdf_path = dev_dir / "DXE.inc"
    if not dsc_path.is_file():
        raise FileNotFoundError(f"Missing device DSC component manifest: {dsc_path}")
    if not fdf_path.is_file():
        raise FileNotFoundError(f"Missing device FDF manifest: {fdf_path}")

    dsc_raw = dsc_path.read_text(encoding="utf-8")
    fdf_raw = fdf_path.read_text(encoding="utf-8")

    dsc_infs: list[str] = []
    for line in dsc_raw.splitlines():
        clean = line.split("#", 1)[0].strip()
        if not clean:
            continue
        m = DSC_BIN_INF_RE.match(clean)
        if m:
            dsc_infs.append(m.group(1))

    fdf_infs: list[str] = []
    fdf_uncommented_lines: list[str] = []
    for line in fdf_raw.splitlines():
        clean = line.split("#", 1)[0].strip()
        fdf_uncommented_lines.append(clean)
        if not clean:
            continue
        m = FDF_BIN_INF_RE.match(clean)
        if m:
            fdf_infs.append(m.group(1))

    if set(dsc_infs) != set(fdf_infs):
        only_dsc = sorted(set(dsc_infs) - set(fdf_infs))
        only_fdf = sorted(set(fdf_infs) - set(dsc_infs))
        raise ValueError(
            f"Binary INF mismatch between {dsc_path} and {fdf_path}: "
            f"only_in_dsc={only_dsc}, only_in_fdf={only_fdf}"
        )

    omitted_guids = {
        normalize_guid(g)
        for g in ((cfg.get("verify") or {}).get("omitted_dxe_guids") or [])
    }

    dxe_specs: list[tuple[str, str, str]] = []
    for rel_inf in dsc_infs:
        drv_dir = PurePosixPath(rel_inf).parent.name
        guid = resolve_driver_guid(rel_inf, drv_dir, cfg, catalog)
        if guid in omitted_guids:
            raise ValueError(
                f"{dsc_path}: driver '{rel_inf}' ({guid}) is listed in verify.omitted_dxe_guids "
                f"and must not be included in DXE.dsc.inc / DXE.inc"
            )
        dxe_specs.append((drv_dir, guid, rel_inf))

    fdf_clean_blob = "\n".join(fdf_uncommented_lines)
    freeform_specs: list[tuple[str, str, str, str]] = [
        (UEFIPLAT_CFG_GUID, "uefiplat.cfg", "uefiplat.cfg", "any")
    ]
    seen_raw_targets: set[str] = {"uefiplat.cfg"}
    for m in FDF_FREEFORM_RE.finditer(fdf_clean_blob):
        fguid = normalize_guid(m.group(1))
        ui_name = m.group(2)
        raw_rel = m.group(3)
        if raw_rel in seen_raw_targets:
            raise ValueError(f"{fdf_path}: duplicate RawFile target {raw_rel!r}")
        seen_raw_targets.add(raw_rel)
        freeform_specs.append((fguid, ui_name, raw_rel, "inner"))

    return {
        "dsc_path": dsc_path,
        "fdf_path": fdf_path,
        "dsc_sha256": sha256_bytes(dsc_raw.encode("utf-8")),
        "fdf_sha256": sha256_bytes(fdf_raw.encode("utf-8")),
        "dxe_specs": dxe_specs,
        "freeform_specs": freeform_specs,
    }


def normalize_uefi_elf_bytes(raw: bytes) -> bytes:
    """Trim zero-padded partition readback tail beyond the ELF64 segment end.

    Factory QFIL/Fastboot ROMs distribute uefi.elf trimmed to its exact ELF segment
    end, whereas 9008/root partition readbacks of uefi_a/b are padded to the full
    partition size with trailing 0x00 bytes. Only pure-zero trailing padding is
    stripped so any non-zero corruption still fails SHA-256 verification.
    """
    if len(raw) < 0x40 or raw[:4] != b"\x7fELF" or raw[4] != 2 or raw[5] != 1:
        return raw
    e_phoff, e_shoff = struct.unpack_from("<QQ", raw, 0x20)
    e_phentsize, e_phnum, e_shentsize, e_shnum = struct.unpack_from("<HHHH", raw, 0x36)
    if e_phnum == 0 or e_phoff + e_phnum * e_phentsize > len(raw):
        return raw
    max_end = 0
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        _p_type, _p_flags, p_offset, _p_vaddr, _p_paddr, p_filesz = struct.unpack_from(
            "<IIQQQQ", raw, off
        )
        if p_filesz > 0:
            max_end = max(max_end, p_offset + p_filesz)
    if e_shnum > 0 and e_shoff > 0:
        max_end = max(max_end, e_shoff + e_shnum * e_shentsize)
    if 0 < max_end < len(raw):
        tail = raw[max_end:]
        if tail == b"\x00" * len(tail):
            return raw[:max_end]
    return raw


def _collect_candidate_firmware_dirs(source: Path) -> list[Path]:
    dirs: list[Path] = []
    if (source / "images").is_dir():
        dirs.append(source / "images")
    dirs.append(source)
    for child in sorted(source.iterdir()):
        if child.is_dir():
            if (child / "images").is_dir():
                dirs.append(child / "images")
            dirs.append(child)
    return dirs


def _select_inputs_from_blob_map(
    raw_map: dict[str, bytes],
    need_dtb: bool,
    expected_uefi_sha256: str | None,
) -> dict | None:
    exp_sha = expected_uefi_sha256.lower() if expected_uefi_sha256 else None

    if not need_dtb:
        fallback: dict | None = None
        for u_name in UEFI_CANDIDATES:
            if u_name in raw_map:
                u_norm = normalize_uefi_elf_bytes(raw_map[u_name])
                cand = {
                    "uefi_raw": u_norm,
                    "uefi_label": u_name,
                    "dtb_kind": "none",
                    "dtb_input_raw": b"",
                    "dtb_label": "",
                }
                if exp_sha and sha256_bytes(u_norm) == exp_sha:
                    return cand
                if fallback is None:
                    fallback = cand
        return fallback

    # 1. Seed-bundle mode: uefi + standalone stock_dtb.dtb
    for dtb_name in STOCK_DTB_CANDIDATES:
        if dtb_name in raw_map:
            fallback = None
            for u_name in UEFI_CANDIDATES:
                if u_name in raw_map:
                    u_norm = normalize_uefi_elf_bytes(raw_map[u_name])
                    cand = {
                        "uefi_raw": u_norm,
                        "uefi_label": u_name,
                        "dtb_kind": "stock_dtb",
                        "dtb_input_raw": raw_map[dtb_name],
                        "dtb_label": dtb_name,
                    }
                    if exp_sha and sha256_bytes(u_norm) == exp_sha:
                        return cand
                    if fallback is None:
                        fallback = cand
            if fallback is not None:
                return fallback

    # 2. Full ROM / 9008 readback paired mode: uefi + vendor_boot
    fallback = None
    for u_name, vb_name in PAIRED_ROM_CANDIDATES:
        if u_name in raw_map and vb_name in raw_map:
            u_norm = normalize_uefi_elf_bytes(raw_map[u_name])
            cand = {
                "uefi_raw": u_norm,
                "uefi_label": u_name,
                "dtb_kind": "vendor_boot",
                "dtb_input_raw": raw_map[vb_name],
                "dtb_label": vb_name,
            }
            if exp_sha and sha256_bytes(u_norm) == exp_sha:
                return cand
            if fallback is None:
                fallback = cand
    if fallback is not None:
        return fallback

    # 3. Unpaired fallback (e.g. uefi_a.img + vendor_boot.img)
    u_hit = next((n for n in UEFI_CANDIDATES if n in raw_map), None)
    vb_hit = next((n for n in VENDOR_BOOT_CANDIDATES if n in raw_map), None)
    if u_hit and vb_hit:
        return {
            "uefi_raw": normalize_uefi_elf_bytes(raw_map[u_hit]),
            "uefi_label": u_hit,
            "dtb_kind": "vendor_boot",
            "dtb_input_raw": raw_map[vb_hit],
            "dtb_label": vb_hit,
        }
    return None


def load_firmware_inputs(
    source: Path | str,
    need_dtb: bool,
    expected_uefi_sha256: str | None,
    *,
    target_dtb_model: str | None = None,
    payload_workers: int = payload_extract.DEFAULT_WORKERS,
    payload_full_vendor_boot: bool = False,
    proxy: str | None = None,
    no_proxy: bool = False,
) -> dict:
    """Load normalized UEFI ELF + DTB source (vendor_boot.img or stock_dtb.dtb).

    Also supports streaming directly from remote HTTP(S) Android A/B OTA payload ZIPs
    or local payload.bin / OTA ZIP files via scripts/payload_extract.py.
    """
    is_remote_url = isinstance(source, str) and payload_extract.is_http_url(source)
    if not is_remote_url:
        source_path = Path(source)
        if not source_path.exists():
            raise FileNotFoundError(f"Firmware source does not exist: {source_path}")
        is_local_payload = payload_extract.is_local_payload_source(source_path)
    else:
        source_path = None
        is_local_payload = False

    if is_remote_url or is_local_payload:
        src_str = source if is_remote_url else str(source_path)
        with tempfile.TemporaryDirectory(prefix="pabl_payload_inputs_") as tmp_dir:
            tmp_path = Path(tmp_dir)
            info = payload_extract.extract_seed_inputs_from_payload(
                src_str,
                tmp_path,
                need_dtb=need_dtb,
                target_dtb_model=target_dtb_model,
                full_vendor_boot=payload_full_vendor_boot,
                workers=payload_workers,
                proxy=proxy,
                no_proxy=no_proxy,
            )
            uefi_raw = Path(str(info["uefi_elf_path"])).read_bytes()
            if not need_dtb:
                return {
                    "uefi_raw": uefi_raw,
                    "uefi_label": "payload:uefi.elf",
                    "dtb_kind": "none",
                    "dtb_input_raw": b"",
                    "dtb_label": "",
                }
            if info["dtb_mode"] == "vendor_boot":
                return {
                    "uefi_raw": uefi_raw,
                    "uefi_label": "payload:uefi.elf",
                    "dtb_kind": "vendor_boot",
                    "dtb_input_raw": Path(str(info["vendor_boot_path"])).read_bytes(),
                    "dtb_label": "payload:vendor_boot.img",
                }
            return {
                "uefi_raw": uefi_raw,
                "uefi_label": "payload:uefi.elf",
                "dtb_kind": "stock_dtb",
                "dtb_input_raw": Path(str(info["stock_dtb_path"])).read_bytes(),
                "dtb_label": "payload:stock_dtb.dtb",
            }

    assert source_path is not None
    source = source_path

    all_candidates = tuple(
        dict.fromkeys([
            *UEFI_CANDIDATES,
            *(STOCK_DTB_CANDIDATES if need_dtb else ()),
            *(VENDOR_BOOT_CANDIDATES if need_dtb else ()),
        ])
    )

    if source.is_dir():
        exp_sha = expected_uefi_sha256.lower() if expected_uefi_sha256 else None
        first_hit: dict | None = None
        for cand_dir in _collect_candidate_firmware_dirs(source):
            present: dict[str, bytes] = {}
            for name in all_candidates:
                fpath = cand_dir / name
                if fpath.is_file():
                    present[name] = fpath.read_bytes()
            if not present:
                continue
            selected = _select_inputs_from_blob_map(present, need_dtb, expected_uefi_sha256)
            if selected is not None:
                if not exp_sha or sha256_bytes(selected["uefi_raw"]) == exp_sha:
                    return selected
                if first_hit is None:
                    first_hit = selected
        if first_hit is not None:
            return first_hit
        raise FileNotFoundError(
            f"Could not find required firmware images (uefi.elf/uefi_a.img + "
            f"{'vendor_boot.img/stock_dtb.dtb' if need_dtb else 'no DTB'}) under {source}"
        )

    # Archive path: preserve sub-second early-exit before super.img on multi-GB ROMs
    if source.stat().st_size > SMALL_ARCHIVE_THRESHOLD_BYTES:
        fast_req = ("uefi.elf", "vendor_boot.img") if need_dtb else ("uefi.elf",)
        try:
            fast_map = firmware_archive.load_firmware_blobs(source, required_files=fast_req)
            selected = _select_inputs_from_blob_map(fast_map, need_dtb, expected_uefi_sha256)
            if selected is not None:
                return selected
        except FileNotFoundError:
            pass

    raw_map = firmware_archive.load_firmware_blobs(
        source,
        required_files=(),
        optional_files=all_candidates,
    )
    selected = _select_inputs_from_blob_map(raw_map, need_dtb, expected_uefi_sha256)
    if selected is None:
        raise FileNotFoundError(
            f"Archive {source} does not contain a complete firmware pair "
            f"(expected uefi.elf/uefi_a.img + {'vendor_boot.img or stock_dtb.dtb' if need_dtb else 'no DTB'})"
        )
    return selected


def parse_sections(
    sec_buf: bytes,
    fv_collector: Callable[[bytes, str], None] | None = None,
    where: str = "outer",
) -> list[tuple[int, bytes]]:
    secs: list[tuple[int, bytes]] = []
    off = 0
    while off + 4 <= len(sec_buf):
        sz = sec_buf[off] | (sec_buf[off + 1] << 8) | (sec_buf[off + 2] << 16)
        stype = sec_buf[off + 3]
        hdr_len = 4
        if sz == 0xFFFFFF:
            if off + 8 > len(sec_buf):
                break
            sz = struct.unpack_from("<I", sec_buf, off + 4)[0]
            hdr_len = 8
        if sz < hdr_len or off + sz > len(sec_buf):
            break
        body = sec_buf[off + hdr_len : off + sz]
        secs.append((stype, body))
        if stype == 0x02 and len(body) >= 20:
            g = str(uuid.UUID(bytes_le=body[:16])).lower()
            doff = struct.unpack_from("<H", body, 16)[0]
            payload = sec_buf[off + doff : off + sz]
            if g == LZMA_CUSTOM_DECOMPRESS_GUID and payload:
                parse_sections(lzma.decompress(payload), fv_collector, "inner")
            elif g == GZIP_CUSTOM_DECOMPRESS_GUID and payload:
                parse_sections(gzip.decompress(payload), fv_collector, "inner")
        elif stype == 0x17 and fv_collector is not None:
            fv_collector(body, where)
        off = align_up(off + sz, 4)
    return secs


def parse_fvs(buf: bytes, where: str = "outer") -> list[dict]:
    entries: list[dict] = []

    def _collect(b: bytes, w: str) -> None:
        pos = 0
        while pos < len(b):
            idx = b.find(b"_FVH", pos)
            if idx < 0 or idx < 0x28:
                break
            fv_start = idx - 0x28
            fv_guid = str(uuid.UUID(bytes_le=b[fv_start + 16 : fv_start + 32])).lower()
            fv_len = struct.unpack_from("<Q", b, fv_start + 32)[0]
            hdr_len, _, ext_off = struct.unpack_from("<HHH", b, fv_start + 48)
            ffs_off = fv_start + hdr_len
            if ext_off:
                ext_sz = struct.unpack_from("<I", b, fv_start + ext_off + 16)[0]
                ffs_off = align_up(fv_start + ext_off + ext_sz, 8)
            fv_end = min(len(b), fv_start + fv_len)
            while ffs_off + 24 <= fv_end:
                hdr = b[ffs_off : ffs_off + 24]
                if hdr == b"\xff" * 24 or hdr == b"\x00" * 24:
                    ffs_off += 8
                    continue
                fguid = str(uuid.UUID(bytes_le=hdr[:16])).lower()
                ftype = hdr[18]
                fattr = hdr[19]
                fsz = hdr[20] | (hdr[21] << 8) | (hdr[22] << 16)
                fhl = 24
                if fattr & 0x01:
                    fsz = struct.unpack_from("<Q", b, ffs_off + 24)[0]
                    fhl = 32
                if fsz < fhl or ffs_off + fsz > fv_end:
                    break
                if ftype != 0xF0:
                    body = b[ffs_off + fhl : ffs_off + fsz]
                    secs = [(0x19, body)] if ftype == 0x01 else parse_sections(body, _collect, w)
                    ui = next(
                        (s[1].decode("utf-16le", "ignore").rstrip("\x00") for s in secs if s[0] == 0x15),
                        "",
                    )
                    entries.append({
                        "where": w,
                        "fv_guid": fv_guid,
                        "guid": fguid,
                        "type": ftype,
                        "type_name": FTYPES.get(ftype, f"0x{ftype:02x}"),
                        "size": fsz,
                        "ui": ui,
                        "sections": secs,
                    })
                ffs_off = align_up(ffs_off + fsz, 8)
            pos = fv_end

    _collect(buf, where)
    return entries


def parse_pe_sections(pe: bytes) -> list[tuple[str, int, int, int, int]]:
    assert pe[:2] == b"MZ", "Invalid PE MZ header"
    e_lfanew = struct.unpack_from("<I", pe, 0x3C)[0]
    assert pe[e_lfanew : e_lfanew + 4] == b"PE\x00\x00", "Invalid PE signature"
    nsec = struct.unpack_from("<H", pe, e_lfanew + 6)[0]
    opt_sz = struct.unpack_from("<H", pe, e_lfanew + 20)[0]
    sh = e_lfanew + 24 + opt_sz
    secs: list[tuple[str, int, int, int, int]] = []
    for i in range(nsec):
        off = sh + i * 40
        name = pe[off : off + 8].rstrip(b"\x00").decode("ascii", "replace")
        vsz, rva, rsz, rptr = struct.unpack_from("<4I", pe, off + 8)
        secs.append((name, vsz, rva, rsz, rptr))
    return secs


def raw_to_rva(secs: list[tuple[str, int, int, int, int]], raw_off: int) -> int:
    for _, _, srva, rsz, rptr in secs:
        if rptr <= raw_off < rptr + rsz:
            return srva + (raw_off - rptr)
    return raw_off


def rva_to_raw(secs: list[tuple[str, int, int, int, int]], rva: int) -> int:
    for _, vsz, srva, rsz, rptr in secs:
        if srva <= rva < srva + max(vsz, rsz):
            return rptr + (rva - srva)
    return rva


def parse_pe_relocs(pe: bytes) -> set[int]:
    e_lfanew = struct.unpack_from("<I", pe, 0x3C)[0]
    magic = struct.unpack_from("<H", pe, e_lfanew + 24)[0]
    dd_off = e_lfanew + 24 + (112 if magic == 0x20B else 96)
    reloc_rva, reloc_sz = struct.unpack_from("<II", pe, dd_off + 5 * 8)
    if reloc_rva == 0 or reloc_sz == 0:
        return set()
    secs = parse_pe_sections(pe)
    raw_start = rva_to_raw(secs, reloc_rva)
    pos = raw_start
    end = min(len(pe), raw_start + reloc_sz)
    covered_rvas: set[int] = set()
    while pos + 8 <= end:
        page_rva, blk_sz = struct.unpack_from("<II", pe, pos)
        if blk_sz < 8 or pos + blk_sz > end:
            break
        cnt = (blk_sz - 8) // 2
        for i in range(cnt):
            entry = struct.unpack_from("<H", pe, pos + 8 + i * 2)[0]
            rtype = entry >> 12
            roff = entry & 0xFFF
            if rtype == 10:
                for b in range(8):
                    covered_rvas.add(page_rva + roff + b)
            elif rtype != 0:
                for b in range(4):
                    covered_rvas.add(page_rva + roff + b)
        pos += blk_sz
    return covered_rvas


ALLOWED_PATCH_SPEC_KEYS = frozenset(
    {"offset", "rva", "orig", "asm", "asm_file", "hex", "symbols", "note"}
)
LINKER_RESERVED_KEYWORDS = frozenset(
    {"SECTIONS", "KEEP", "AT", "MEMORY", "PHDRS", "VERSION", "ENTRY", "PROVIDE"}
)
ASM_SYMBOL_RE = re.compile(r"^[A-Za-z_.$][A-Za-z0-9_.$]*$")
AUTO_RVA_SYMBOL_RE = re.compile(r"\brva_0x([0-9a-fA-F]+)\b")
ASM_LEADING_LABEL_RE = re.compile(r"^[A-Za-z0-9_.$]+:\s*")
ASM_STMT_RE = re.compile(r"^([A-Za-z][A-Za-z0-9_.]*)\s+(.+)$")
BARE_NUM_TARGET_RE = re.compile(r"^#?[+-]?(?:0[xX][0-9a-fA-F]+|[0-9]+)$")

_LLVM_TOOLS_CACHE: tuple[str, str] | None = None
_ASM_DRIVER_CACHE: dict[tuple, dict[int, bytes]] = {}


@dataclass(frozen=True)
class NormalizedPatchSpec:
    offset: int
    offset_raw: str
    kind: str  # "hex" | "asm" | "asm_file"
    payload: str
    asm_path: Path | None
    explicit_rva: int | None
    orig_bytes: bytes | None
    symbols: tuple[tuple[str, int], ...]
    note: str
    source_label: str


@dataclass(frozen=True)
class ResolvedPatch:
    offset: int
    offset_raw: str
    rva: int
    kind: str
    patch_bytes: bytes
    orig_bytes: bytes | None
    note: str
    source_label: str


def _resolve_llvm_asm_tools() -> tuple[str, str]:
    global _LLVM_TOOLS_CACHE
    if _LLVM_TOOLS_CACHE is not None:
        return _LLVM_TOOLS_CACHE

    search_dirs: list[Path] = []
    env_bin = os.environ.get("CLANG_BIN", "").strip()
    if env_bin:
        search_dirs.append(Path(env_bin))
    search_dirs.append(Path("/usr/lib/llvm-14/bin"))

    clang_path: str | None = None
    lld_path: str | None = None
    for d in search_dirs:
        c = d / "clang"
        l = d / "ld.lld"
        if c.is_file() and os.access(c, os.X_OK) and l.is_file() and os.access(l, os.X_OK):
            clang_path, lld_path = str(c), str(l)
            break

    if clang_path is None or lld_path is None:
        clang_path = shutil.which("clang-14") or shutil.which("clang")
        lld_path = shutil.which("ld.lld-14") or shutil.which("ld.lld")

    if not clang_path or not lld_path:
        raise RuntimeError(
            "Missing LLVM AArch64 assembler/linker (clang + ld.lld); "
            "run inside WSL2/Linux with LLVM-14 installed or set CLANG_BIN."
        )

    _LLVM_TOOLS_CACHE = (clang_path, lld_path)
    return _LLVM_TOOLS_CACHE


def resolve_device_asm_path(cfg: dict | None, asm_file: str) -> Path:
    if not cfg or not cfg.get("device"):
        raise ValueError(f"asm_file {asm_file!r} requires a loaded device profile context")
    if not isinstance(asm_file, str) or not asm_file.strip():
        raise ValueError(f"Invalid empty asm_file {asm_file!r}")
    raw = asm_file.strip()
    asm_root = (ROOT / "scripts" / "devices" / str(cfg["device"]) / "asm").resolve()
    cand = (asm_root / raw).resolve()
    if Path(raw).is_absolute() or not cand.is_relative_to(asm_root) or not cand.is_file():
        raise ValueError(
            f"Invalid asm_file {asm_file!r} for device {cfg['device']!r} "
            f"(must exist under {asm_root})"
        )
    return cand


def _parse_hex_bytes(raw: Any, field_name: str, ctx: str) -> bytes:
    if not isinstance(raw, str) or not raw.strip():
        raise ValueError(f"{ctx}: {field_name} must be a non-empty hex string")
    try:
        out = bytes.fromhex(raw.strip())
    except ValueError as exc:
        raise ValueError(f"{ctx}: invalid hex in {field_name} ({raw!r}): {exc}") from exc
    if not out:
        raise ValueError(f"{ctx}: {field_name} must decode to at least 1 byte")
    return out


def _strip_asm_comments(asm_text: str) -> str:
    no_block = re.sub(r"/\*.*?\*/", " ", asm_text, flags=re.DOTALL)
    lines = [line.split("//", 1)[0] for line in no_block.splitlines()]
    return "\n".join(lines)


def _split_top_level_operands(operands: str) -> list[str]:
    parts: list[str] = []
    depth = 0
    cur: list[str] = []
    for ch in operands:
        if ch in "([":
            depth += 1
        elif ch in ")]" and depth > 0:
            depth -= 1
        if ch == "," and depth == 0:
            parts.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    parts.append("".join(cur).strip())
    return parts


def _check_no_bare_numeric_pc_targets(clean_asm: str, source_label: str) -> None:
    """Reject bare integer targets on PC-relative AArch64 instructions.

    Clang's integrated assembler treats `b 0x424c` as `b (. + 0x424c)` rather than
    branching to target RVA `0x424c`. Authors must use `rva_0x424c`, an explicit symbol
    in `symbols`, a local label, or `. + <offset>`.
    """
    for raw_line in clean_asm.splitlines():
        for raw_stmt in raw_line.split(";"):
            stmt = raw_stmt.strip()
            while stmt:
                m_lbl = ASM_LEADING_LABEL_RE.match(stmt)
                if not m_lbl:
                    break
                stmt = stmt[m_lbl.end() :].strip()
            if not stmt or stmt.startswith("."):
                continue
            m = ASM_STMT_RE.match(stmt)
            if not m:
                continue
            mnem = m.group(1).lower()
            ops_str = m.group(2).strip()
            target: str | None = None
            if mnem in {"b", "bl"} or mnem.startswith(("b.", "bc.")):
                target = ops_str
            elif mnem in {"cbz", "cbnz", "tbz", "tbnz", "adr", "adrp"}:
                parts = _split_top_level_operands(ops_str)
                if len(parts) >= 2:
                    target = parts[-1]
            elif mnem in {"ldr", "ldrsw", "prfm"}:
                parts = _split_top_level_operands(ops_str)
                if len(parts) == 2 and "[" not in parts[1] and not parts[1].startswith("="):
                    target = parts[1]
            if target and BARE_NUM_TARGET_RE.match(target):
                raise ValueError(
                    f"{source_label}: bare numeric PC-relative target {target!r} in '{stmt}' "
                    f"is assembled by Clang as PC+offset rather than target RVA; "
                    f"use 'rva_0x<hex>', a named entry in 'symbols', or '. + <offset>'"
                )


def normalize_driver_patch_specs(
    cfg: dict | None,
    drv_name: str,
    patch_specs: list,
) -> list[NormalizedPatchSpec]:
    if not isinstance(patch_specs, list):
        raise ValueError(f"{drv_name}: dxe_binary_patches entry must be a list")

    out: list[NormalizedPatchSpec] = []
    for idx, entry in enumerate(patch_specs):
        ctx = f"{drv_name} patch[{idx}]"
        if isinstance(entry, (list, tuple)):
            if len(entry) != 2:
                raise ValueError(f"{ctx}: legacy list entry must be [offset, hex_str]")
            off_raw_val, hex_raw = entry
            off = device_config.parse_int(off_raw_val)
            if off < 0:
                raise ValueError(f"{ctx}: negative offset 0x{off:X}")
            off_raw_str = str(off_raw_val).strip() if isinstance(off_raw_val, str) else f"0x{off:05X}"
            patch_b = _parse_hex_bytes(hex_raw, "hex", ctx)
            out.append(
                NormalizedPatchSpec(
                    offset=off,
                    offset_raw=off_raw_str,
                    kind="hex",
                    payload=patch_b.hex(),
                    asm_path=None,
                    explicit_rva=None,
                    orig_bytes=None,
                    symbols=(),
                    note="",
                    source_label=f"{drv_name}@0x{off:X}[hex]",
                )
            )
            continue

        if not isinstance(entry, dict):
            raise ValueError(f"{ctx}: expected [offset, hex] list or patch spec object")

        unknown_keys = sorted(set(entry.keys()) - ALLOWED_PATCH_SPEC_KEYS)
        if unknown_keys:
            raise ValueError(f"{ctx}: unsupported patch spec keys {unknown_keys}")
        if "offset" not in entry:
            raise ValueError(f"{ctx}: missing required key 'offset'")

        off_raw_val = entry["offset"]
        off = device_config.parse_int(off_raw_val)
        if off < 0:
            raise ValueError(f"{ctx}: negative offset 0x{off:X}")
        off_raw_str = str(off_raw_val).strip() if isinstance(off_raw_val, str) else f"0x{off:05X}"

        payload_keys = [k for k in ("asm", "asm_file", "hex") if entry.get(k) is not None]
        if len(payload_keys) != 1:
            raise ValueError(
                f"{ctx} (@0x{off:X}): specify exactly one of 'asm', 'asm_file', or 'hex' "
                f"(got {payload_keys or 'none'})"
            )
        kind = payload_keys[0]

        explicit_rva: int | None = None
        if entry.get("rva") is not None:
            explicit_rva = device_config.parse_int(entry["rva"])
            if explicit_rva < 0:
                raise ValueError(f"{ctx}: negative rva 0x{explicit_rva:X}")

        orig_bytes: bytes | None = None
        if entry.get("orig") is not None:
            orig_bytes = _parse_hex_bytes(entry["orig"], "orig", f"{ctx} (@0x{off:X})")

        note = ""
        if entry.get("note") is not None:
            if not isinstance(entry["note"], str):
                raise ValueError(f"{ctx}: 'note' must be a string")
            note = entry["note"].strip()

        raw_syms = entry.get("symbols")
        sym_items: list[tuple[str, int]] = []
        if raw_syms is not None:
            if kind == "hex":
                raise ValueError(f"{ctx} (@0x{off:X}): 'symbols' is only valid with 'asm' or 'asm_file'")
            if not isinstance(raw_syms, dict):
                raise ValueError(f"{ctx} (@0x{off:X}): 'symbols' must be an object mapping name -> address")
            for sname, sval in sorted(raw_syms.items()):
                if (
                    not isinstance(sname, str)
                    or not ASM_SYMBOL_RE.match(sname)
                    or sname in LINKER_RESERVED_KEYWORDS
                ):
                    raise ValueError(f"{ctx} (@0x{off:X}): invalid symbol identifier {sname!r}")
                saddr = device_config.parse_int(sval)
                if saddr < 0:
                    raise ValueError(f"{ctx} (@0x{off:X}): negative address for symbol {sname!r}")
                sym_items.append((sname, saddr))

        asm_path: Path | None = None
        if kind == "hex":
            patch_b = _parse_hex_bytes(entry["hex"], "hex", f"{ctx} (@0x{off:X})")
            payload = patch_b.hex()
            source_label = f"{drv_name}@0x{off:X}[hex]"
        elif kind == "asm":
            raw_asm = entry["asm"]
            if isinstance(raw_asm, str):
                payload = raw_asm.strip()
            elif isinstance(raw_asm, list) and raw_asm and all(isinstance(x, str) for x in raw_asm):
                payload = "\n".join(x.strip() for x in raw_asm if x.strip())
            else:
                raise ValueError(
                    f"{ctx} (@0x{off:X}): 'asm' must be a non-empty string or list of instruction strings"
                )
            if not payload:
                raise ValueError(f"{ctx} (@0x{off:X}): 'asm' must not be empty")
            if off % 4 != 0:
                raise ValueError(f"{ctx}: ASM patch offset 0x{off:X} must be 4-byte aligned")
            source_label = f"{drv_name}@0x{off:X}[asm]"
        else:
            asm_path = resolve_device_asm_path(cfg, entry["asm_file"])
            payload = entry["asm_file"].strip()
            if off % 4 != 0:
                raise ValueError(f"{ctx}: ASM patch offset 0x{off:X} must be 4-byte aligned")
            source_label = f"{drv_name}@0x{off:X}[{payload}]"

        out.append(
            NormalizedPatchSpec(
                offset=off,
                offset_raw=off_raw_str,
                kind=kind,
                payload=payload,
                asm_path=asm_path,
                explicit_rva=explicit_rva,
                orig_bytes=orig_bytes,
                symbols=tuple(sym_items),
                note=note,
                source_label=source_label,
            )
        )
    return out


def _assemble_driver_asm_sites(
    drv_name: str,
    asm_sites: list[tuple[int, int, NormalizedPatchSpec, str]],
) -> dict[int, bytes]:
    """Assemble and RVA-link all ASM patch sites of a single DXE driver in one clang + ld.lld pass."""
    cache_key = (
        drv_name,
        tuple(
            (idx, rva, spec.kind, sha256_bytes(asm_src.encode("utf-8")), spec.symbols)
            for idx, rva, spec, asm_src in asm_sites
        ),
    )
    cached = _ASM_DRIVER_CACHE.get(cache_key)
    if cached is not None:
        return cached

    merged_symbols: dict[str, int] = {}
    for _idx, rva, spec, asm_src in asm_sites:
        if rva % 4 != 0:
            raise ValueError(f"{spec.source_label}: target RVA 0x{rva:X} must be 4-byte aligned")
        clean_asm = _strip_asm_comments(asm_src)
        _check_no_bare_numeric_pc_targets(clean_asm, spec.source_label)
        for sname, saddr in spec.symbols:
            prev = merged_symbols.get(sname)
            if prev is not None and prev != saddr:
                raise ValueError(
                    f"{drv_name}: conflicting symbol {sname!r} definitions "
                    f"(0x{prev:X} vs 0x{saddr:X})"
                )
            merged_symbols[sname] = saddr
        for m_rva in AUTO_RVA_SYMBOL_RE.finditer(clean_asm):
            tok = m_rva.group(0)
            addr_val = int(m_rva.group(1), 16)
            prev = merged_symbols.get(tok)
            if prev is not None and prev != addr_val:
                raise ValueError(
                    f"{drv_name}: auto RVA symbol {tok!r} conflicts with explicit value 0x{prev:X}"
                )
            merged_symbols[tok] = addr_val

    clang_bin, lld_bin = _resolve_llvm_asm_tools()

    with tempfile.TemporaryDirectory(prefix=f"pabl_asm_{drv_name}_") as tmp_str:
        tmp_dir = Path(tmp_str)
        src_names: list[str] = []
        obj_names: list[str] = []
        for slot, (_idx, _rva, _spec, asm_src) in enumerate(asm_sites):
            sname = f"site_{slot}.S"
            oname = f"site_{slot}.o"
            (tmp_dir / sname).write_text(f".text\n{asm_src}\n", encoding="utf-8", newline="\n")
            src_names.append(sname)
            obj_names.append(oname)

        comp = subprocess.run(
            [clang_bin, "--target=aarch64-linux-gnu", "-c", *src_names],
            cwd=str(tmp_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if comp.returncode != 0:
            raise ValueError(
                f"{drv_name}: AArch64 ASM compilation failed:\n{comp.stderr.strip() or comp.stdout.strip()}"
            )

        ld_lines = [f"{sname} = 0x{saddr:x};" for sname, saddr in sorted(merged_symbols.items())]
        ld_lines.append("SECTIONS {")
        lma_cursor = 0x10000
        expected_sec_rva: dict[str, tuple[int, int, str]] = {}
        for slot, (orig_idx, rva, spec, _asm_src) in enumerate(asm_sites):
            sec_name = f".patch_{slot}"
            obj_sz = (tmp_dir / obj_names[slot]).stat().st_size
            ld_lines.append(
                f"  {sec_name} 0x{rva:x} : AT(0x{lma_cursor:x}) {{ KEEP({obj_names[slot]}(.text .text.*)) }}"
            )
            lma_cursor += max(0x10000, align_up(obj_sz, 0x1000))
            expected_sec_rva[sec_name] = (orig_idx, rva, spec.source_label)
        ld_lines.append("  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }")
        ld_lines.append("}")

        ld_path = tmp_dir / "patch_link.ld"
        ld_path.write_text("\n".join(ld_lines) + "\n", encoding="utf-8", newline="\n")

        linked_path = tmp_dir / "linked.elf"
        link = subprocess.run(
            [lld_bin, "--fatal-warnings", "-e", "0", "-T", ld_path.name, *obj_names, "-o", linked_path.name],
            cwd=str(tmp_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if link.returncode != 0:
            raise ValueError(
                f"{drv_name}: AArch64 ASM RVA link failed:\n{link.stderr.strip() or link.stdout.strip()}"
            )

        elf = linked_path.read_bytes()

    if len(elf) < 0x40 or elf[:4] != b"\x7fELF" or elf[4] != 2 or elf[5] != 1:
        raise RuntimeError(f"{drv_name}: unexpected ELF64 output from ld.lld")
    e_shoff = struct.unpack_from("<Q", elf, 0x28)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", elf, 0x3A)
    shstr_off, shstr_sz = struct.unpack_from("<QQ", elf, e_shoff + e_shstrndx * e_shentsize + 0x18)
    shstr = elf[shstr_off : shstr_off + shstr_sz]

    out_by_idx: dict[int, bytes] = {}
    for i in range(e_shnum):
        sh = elf[e_shoff + i * e_shentsize : e_shoff + (i + 1) * e_shentsize]
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size = struct.unpack_from("<IIQQQQ", sh, 0)
        nul = shstr.find(b"\x00", sh_name)
        name = shstr[sh_name : (nul if nul >= 0 else len(shstr))].decode("ascii", "replace")
        if not (sh_flags & 0x2):  # SHF_ALLOC
            continue
        if name in expected_sec_rva:
            orig_idx, exp_rva, src_lbl = expected_sec_rva[name]
            if sh_type != 1:  # SHT_PROGBITS
                raise ValueError(f"{src_lbl}: expected SHT_PROGBITS section, got type {sh_type}")
            if sh_addr != exp_rva:
                raise ValueError(f"{src_lbl}: linked VMA 0x{sh_addr:X} != expected RVA 0x{exp_rva:X}")
            if sh_size == 0 or sh_size % 4 != 0:
                raise ValueError(
                    f"{src_lbl}: assembled payload size {sh_size}B must be a positive multiple of 4"
                )
            out_by_idx[orig_idx] = elf[sh_offset : sh_offset + sh_size]
        elif sh_size > 0:
            raise ValueError(
                f"{drv_name}: unexpected allocated section {name!r} ({sh_size}B) in ASM patch; "
                f"all instructions/literals must reside in .text"
            )

    if len(out_by_idx) != len(asm_sites):
        missing = [
            spec.source_label
            for orig_idx, _rva, spec, _src in asm_sites
            if orig_idx not in out_by_idx
        ]
        raise ValueError(f"{drv_name}: ASM sites produced no .text output: {missing}")

    _ASM_DRIVER_CACHE[cache_key] = out_by_idx
    return out_by_idx


def resolve_driver_patches(
    cfg: dict | None,
    drv_name: str,
    patch_specs: list,
    pe_secs: list[tuple[str, int, int, int, int]] | None = None,
) -> list[ResolvedPatch]:
    norm_specs = normalize_driver_patch_specs(cfg, drv_name, patch_specs)
    if not norm_specs:
        return []

    site_rvas: list[int] = []
    asm_sites: list[tuple[int, int, NormalizedPatchSpec, str]] = []
    for idx, spec in enumerate(norm_specs):
        if pe_secs is not None:
            actual_rva = raw_to_rva(pe_secs, spec.offset)
            if spec.explicit_rva is not None and spec.explicit_rva != actual_rva:
                raise ValueError(
                    f"{spec.source_label}: declared rva 0x{spec.explicit_rva:X} != "
                    f"PE section RVA 0x{actual_rva:X}"
                )
            rva = actual_rva
        else:
            rva = spec.explicit_rva if spec.explicit_rva is not None else spec.offset
        site_rvas.append(rva)

        if spec.kind == "asm":
            asm_sites.append((idx, rva, spec, spec.payload))
        elif spec.kind == "asm_file":
            assert spec.asm_path is not None
            asm_sites.append((idx, rva, spec, spec.asm_path.read_text(encoding="utf-8")))

    assembled_map = _assemble_driver_asm_sites(drv_name, asm_sites) if asm_sites else {}

    resolved: list[ResolvedPatch] = []
    for idx, spec in enumerate(norm_specs):
        if spec.kind == "hex":
            patch_b = bytes.fromhex(spec.payload)
        else:
            patch_b = assembled_map[idx]
        resolved.append(
            ResolvedPatch(
                offset=spec.offset,
                offset_raw=spec.offset_raw,
                rva=site_rvas[idx],
                kind=spec.kind,
                patch_bytes=patch_b,
                orig_bytes=spec.orig_bytes,
                note=spec.note,
                source_label=spec.source_label,
            )
        )

    ordered = sorted(resolved, key=lambda item: (item.offset, len(item.patch_bytes)))
    for prev, cur in zip(ordered, ordered[1:]):
        prev_end = prev.offset + len(prev.patch_bytes)
        if prev_end > cur.offset:
            raise ValueError(
                f"{drv_name}: overlapping patch ranges {prev.source_label} "
                f"[0x{prev.offset:X}, 0x{prev_end:X}) and {cur.source_label} "
                f"[0x{cur.offset:X}, 0x{cur.offset + len(cur.patch_bytes):X})"
            )
    return resolved


def resolve_all_device_patches(cfg: dict) -> dict[str, list[ResolvedPatch]]:
    patch_table = (cfg.get("verify") or {}).get("dxe_binary_patches") or {}
    if not isinstance(patch_table, dict):
        raise ValueError(f"{cfg.get('_config_path', '<cfg>')}: verify.dxe_binary_patches must be an object")
    return {
        drv_name: resolve_driver_patches(cfg, drv_name, raw_specs, pe_secs=None)
        for drv_name, raw_specs in patch_table.items()
    }


def validate_device_patch_table(cfg: dict) -> None:
    patch_table = (cfg.get("verify") or {}).get("dxe_binary_patches") or {}
    if not isinstance(patch_table, dict):
        raise ValueError(f"{cfg.get('_config_path', '<cfg>')}: verify.dxe_binary_patches must be an object")
    for drv_name, raw_specs in patch_table.items():
        normalize_driver_patch_specs(cfg, drv_name, raw_specs)


def apply_strict_configured_patches(
    drv_name: str,
    pe_bytes: bytes,
    patch_specs: list,
    expected_patched_sha256: str | None,
    baseline_version: str,
    expected_source_sha256: str | None = None,
    cfg: dict | None = None,
) -> tuple[bytes, list[dict]]:
    """Apply ASM or HEX binary patches strictly at configured offsets and enforce locked SHA-256."""
    if expected_source_sha256 is not None and sha256_bytes(pe_bytes) != expected_source_sha256.lower():
        raise BaselineMismatchError(
            f"{drv_name}.efi: source SHA-256 mismatch before patching, requires {baseline_version}"
        )
    if not patch_specs:
        if expected_patched_sha256:
            actual_sha = sha256_bytes(pe_bytes)
            if actual_sha != expected_patched_sha256.lower():
                raise BaselineMismatchError(
                    f"{drv_name}.efi: SHA-256 mismatch against locked baseline {baseline_version} "
                    f"(got {actual_sha}, expected {expected_patched_sha256.lower()})"
                )
        return pe_bytes, []

    if not expected_patched_sha256:
        raise ValueError(
            f"{drv_name}: verify.dxe_binary_patches is non-empty, so "
            f"firmware_extract.patched_dxe_sha256[{drv_name!r}] must be declared"
        )

    secs = parse_pe_sections(pe_bytes)
    resolved_patches = resolve_driver_patches(cfg, drv_name, patch_specs, pe_secs=secs)
    relocs = parse_pe_relocs(pe_bytes)
    buf = bytearray(pe_bytes)
    records: list[dict] = []

    for rp in resolved_patches:
        off = rp.offset
        patch = rp.patch_bytes
        if off < 0 or off + len(patch) > len(buf):
            raise BaselineMismatchError(
                f"{drv_name}.efi: configured patch offset 0x{off:X} (+{len(patch)}B) out of bounds "
                f"(size=0x{len(buf):X}); requires stock firmware {baseline_version}"
            )
        if rp.orig_bytes is not None:
            if off + len(rp.orig_bytes) > len(pe_bytes):
                raise BaselineMismatchError(
                    f"{drv_name}.efi: expected orig check @ 0x{off:X} (+{len(rp.orig_bytes)}B) "
                    f"out of bounds (size=0x{len(pe_bytes):X}); requires stock firmware {baseline_version}"
                )
            actual_orig_prefix = pe_bytes[off : off + len(rp.orig_bytes)]
            if actual_orig_prefix != rp.orig_bytes:
                raise BaselineMismatchError(
                    f"{drv_name}.efi: stock bytes mismatch before patching @ 0x{off:X} ({rp.source_label}): "
                    f"got {actual_orig_prefix.hex()}, expected {rp.orig_bytes.hex()}; "
                    f"requires stock firmware {baseline_version}"
                )
        rva = rp.rva
        collisions = [hex(r) for r in range(rva, rva + len(patch)) if r in relocs]
        if collisions:
            raise BaselineMismatchError(
                f"{drv_name}.efi: PE .reloc collision at configured offset 0x{off:X} ({collisions[:4]}); "
                f"requires stock firmware {baseline_version}"
            )
        orig = bytes(buf[off : off + len(patch)])
        buf[off : off + len(patch)] = patch
        rec = {
            "offset": f"0x{off:05X}",
            "kind": rp.kind,
            "orig_hex": orig.hex(),
            "patch_hex": patch.hex(),
        }
        if rp.note:
            rec["note"] = rp.note
        records.append(rec)

    out_bytes = bytes(buf)
    actual_sha = sha256_bytes(out_bytes)
    if actual_sha != expected_patched_sha256.lower():
        raise BaselineMismatchError(
            f"{drv_name}.efi: post-patch SHA-256 mismatch against locked baseline {baseline_version} "
            f"(got {actual_sha}, expected {expected_patched_sha256.lower()}). "
            f"Cross-version heuristic patching is intentionally disabled; please supply unmodified "
            f"stock firmware {baseline_version}."
        )
    return out_bytes, records


def parse_fdt_root_strings(dtb: bytes) -> dict[str, list[str]]:
    """Parse string-list properties ('model', 'compatible') on the FDT root node ('/')."""
    if len(dtb) < 40:
        return {}
    magic, total_sz, off_struct, off_strings, _, _, _, _, _, sz_struct = struct.unpack_from(
        ">10I", dtb, 0
    )
    if magic != 0xD00DFEED or total_sz > len(dtb) or off_struct + sz_struct > len(dtb):
        return {}
    props: dict[str, list[str]] = {}
    p = off_struct
    end = off_struct + sz_struct
    depth = 0
    while p + 4 <= end:
        tok = struct.unpack_from(">I", dtb, p)[0]
        p += 4
        if tok == 1:  # FDT_BEGIN_NODE
            nul = dtb.find(b"\x00", p, end)
            if nul < 0:
                break
            p = align_up(nul + 1, 4)
            depth += 1
            if depth > 1:
                break
        elif tok == 2:  # FDT_END_NODE
            break
        elif tok == 3:  # FDT_PROP
            if p + 8 > end:
                break
            plen, nameoff = struct.unpack_from(">II", dtb, p)
            p += 8
            pval = dtb[p : p + plen]
            p = align_up(p + plen, 4)
            if depth == 1 and off_strings + nameoff < len(dtb):
                snul = dtb.find(b"\x00", off_strings + nameoff)
                if snul >= 0:
                    pname = dtb[off_strings + nameoff : snul].decode("ascii", "replace")
                    if pname in ("model", "compatible"):
                        props[pname] = [
                            s.decode("ascii", "replace")
                            for s in pval.rstrip(b"\x00").split(b"\x00")
                            if s
                        ]
        elif tok == 4:  # FDT_NOP
            continue
        elif tok == 9:  # FDT_END
            break
        else:
            break
    return props


def validate_single_dtb(
    dtb: bytes,
    target_model: str | None,
    expected_dtb_sha256: str | None,
    baseline_version: str,
    source_label: str,
) -> bytes:
    if len(dtb) < 40:
        raise BaselineMismatchError(f"{source_label}: truncated DTB ({len(dtb)} bytes)")
    magic, ts = struct.unpack_from(">II", dtb, 0)
    if magic != 0xD00DFEED or ts != len(dtb):
        raise BaselineMismatchError(
            f"{source_label}: invalid standalone FDT header (magic=0x{magic:08X}, "
            f"totalsize={ts}, file_len={len(dtb)})"
        )
    if target_model:
        models = parse_fdt_root_strings(dtb).get("model", [])
        if target_model not in models:
            raise BaselineMismatchError(
                f"{source_label}: DTB root model {models} does not match expected "
                f"{target_model!r} for baseline {baseline_version}"
            )
    actual_sha = sha256_bytes(dtb)
    if expected_dtb_sha256 and actual_sha != expected_dtb_sha256.lower():
        raise BaselineMismatchError(
            f"{source_label}: DTB SHA-256 mismatch against locked baseline {baseline_version} "
            f"(got {actual_sha}, expected {expected_dtb_sha256.lower()})"
        )
    return dtb


def extract_vendor_boot_target_dtb(
    vb: bytes,
    target_model: str | None,
    expected_dtb_sha256: str | None,
    baseline_version: str,
    source_label: str = "vendor_boot.img",
) -> bytes:
    """Extract target SoC DTB (by root model or first FDT) from vendor_boot.img."""
    if len(vb) < 28 + 2048 + 28 or vb[:8] != b"VNDRBOOT":
        raise BaselineMismatchError(f"{source_label}: invalid VNDRBOOT magic {vb[:8]!r}")
    _, page_sz, _, _, vram_sz = struct.unpack_from("<5I", vb, 8)
    hdr_sz, dtb_sz = struct.unpack_from("<II", vb, 28 + 2048 + 20)
    dtb_off = align_up(hdr_sz, page_sz) + align_up(vram_sz, page_sz)
    if dtb_sz == 0 or dtb_off + dtb_sz > len(vb):
        raise BaselineMismatchError(f"{source_label}: invalid vendor_boot DTB range")
    dtb_blob = vb[dtb_off : dtb_off + dtb_sz]

    dtbs: list[tuple[bytes, dict[str, list[str]]]] = []
    pos = 0
    while pos + 8 <= len(dtb_blob):
        magic, ts = struct.unpack_from(">II", dtb_blob, pos)
        if magic != 0xD00DFEED or ts == 0 or pos + ts > len(dtb_blob):
            break
        one = dtb_blob[pos : pos + ts]
        dtbs.append((one, parse_fdt_root_strings(one)))
        pos += ts

    if not dtbs:
        raise BaselineMismatchError(f"{source_label}: no valid FDT headers found in DTB payload")

    selected: bytes | None = None
    if target_model:
        for one, props in dtbs:
            if target_model in props.get("model", []):
                selected = one
                break
        if selected is None:
            found_models = [props.get("model", [""])[0] for _, props in dtbs]
            raise BaselineMismatchError(
                f"{source_label}: target DTB model {target_model!r} not found among "
                f"{found_models}; requires stock firmware {baseline_version}"
            )
    else:
        selected = dtbs[0][0]

    return validate_single_dtb(
        selected,
        target_model=target_model,
        expected_dtb_sha256=expected_dtb_sha256,
        baseline_version=baseline_version,
        source_label=source_label,
    )


def generate_inf_text(base_name: str, file_guid: str, has_depex: bool) -> str:
    bin_lines = []
    if has_depex:
        bin_lines.append(f"   DXE_DEPEX|{base_name}.depex|*")
    bin_lines.append(f"   PE32|{base_name}.efi|*")
    return (
        "[Defines]\n"
        "  INF_VERSION    = 0x0001001B\n"
        f"  BASE_NAME      = {base_name}\n"
        f"  FILE_GUID      = {file_guid.upper()}\n"
        "  MODULE_TYPE    = DXE_DRIVER\n"
        "  VERSION_STRING = 1.0\n"
        "  ENTRY_POINT    = EfiEntry\n\n"
        "[Binaries.AARCH64]\n"
        + "\n".join(bin_lines)
        + "\n\n[Depex]\n  TRUE\n"
    )


def compute_profile_extract_digest(cfg: dict, manifest: dict) -> str:
    patch_table = (cfg.get("verify") or {}).get("dxe_binary_patches") or {}
    asm_files_sha256: dict[str, str] = {}
    if isinstance(patch_table, dict):
        for drv_name, raw_specs in sorted(patch_table.items()):
            for norm in normalize_driver_patch_specs(cfg, drv_name, raw_specs):
                if norm.asm_path is not None:
                    rel = norm.asm_path.relative_to(ROOT).as_posix()
                    asm_files_sha256[rel] = sha256_bytes(norm.asm_path.read_bytes())
    payload: dict[str, Any] = {
        "device": cfg["device"],
        "package": cfg["package"],
        "intermediate_dtb_rel": resolve_intermediate_dtb_relpath(cfg),
        "firmware_extract": cfg.get("firmware_extract") or {},
        "dxe_binary_patches": patch_table,
        "omitted_dxe_guids": (cfg.get("verify") or {}).get("omitted_dxe_guids") or [],
        "required_raw_files": (cfg.get("verify") or {}).get("required_raw_files") or [],
        "dsc_inc_sha256": manifest["dsc_sha256"],
        "fdf_inc_sha256": manifest["fdf_sha256"],
        "dxe_specs": manifest["dxe_specs"],
    }
    if asm_files_sha256:
        payload["dxe_asm_files_sha256"] = asm_files_sha256
    return sha256_bytes(json.dumps(payload, sort_keys=True).encode("utf-8"))


def is_cache_valid(out_dir: Path, cfg: dict, manifest: dict) -> bool:
    stamp_path = out_dir / STAMP_FILENAME
    if not stamp_path.is_file():
        return False
    try:
        stamp = json.loads(stamp_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    if stamp.get("profile_extract_digest") != compute_profile_extract_digest(cfg, manifest):
        return False
    expected_files: dict[str, str] = stamp.get("files") or {}
    if not expected_files:
        return False
    for rel_str, exp_sha in expected_files.items():
        fpath = out_dir / Path(rel_str)
        if not fpath.is_file() or sha256_bytes(fpath.read_bytes()) != exp_sha:
            return False

    # Reject cache if stale untracked files linger under Binaries/ or DeviceTreeBlob/
    expected_set = set(expected_files.keys())
    for sub_name in ("Binaries", "DeviceTreeBlob"):
        sub_dir = out_dir / sub_name
        if sub_dir.is_dir():
            for item in sub_dir.rglob("*"):
                if item.is_file() and item.relative_to(out_dir).as_posix() not in expected_set:
                    return False
    return True


def try_reconcile_subset_cache(
    out_dir: Path,
    device_spec: str,
    cfg: dict,
    manifest: dict,
    catalog: dict,
) -> bool:
    """Prune newly-omitted DXEs from an already-verified baseline cache without re-unpacking ROMs.

    Succeeds only when the existing stamp matches the locked baseline hashes, patch count, and
    patched DXE hashes, every currently active manifest artifact already exists on disk with its
    verified SHA-256, and every extra cached file belongs exclusively to a driver listed in
    verify.omitted_dxe_guids.
    """
    stamp_path = out_dir / STAMP_FILENAME
    if not stamp_path.is_file():
        return False
    try:
        stamp = json.loads(stamp_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False

    ext_cfg = cfg.get("firmware_extract") or {}
    vcfg = cfg.get("verify") or {}
    baseline_version = str(ext_cfg.get("baseline_version") or "").strip()
    expected_uefi_sha256 = str(ext_cfg.get("uefi_elf_sha256") or "").strip().lower()
    expected_vb_sha256 = str(ext_cfg.get("vendor_boot_sha256") or "").strip().lower()
    expected_dtb_sha256 = str(ext_cfg.get("android_dtb_sha256") or "").strip().lower()
    expected_raw_count = ext_cfg.get("expected_raw_files_count")
    patched_sha_map = {
        k: str(v).lower() for k, v in (ext_cfg.get("patched_dxe_sha256") or {}).items()
    }
    patch_table = dict(vcfg.get("dxe_binary_patches") or {})
    required_raw_files = list(vcfg.get("required_raw_files") or [])
    rel_dtb_out = resolve_intermediate_dtb_relpath(cfg)

    if stamp.get("device_spec") != device_spec or stamp.get("baseline_version") != baseline_version:
        return False
    if str(stamp.get("uefi_elf_sha256") or "").lower() != expected_uefi_sha256:
        return False
    vb_old = stamp.get("vendor_boot_sha256")
    if expected_vb_sha256 and vb_old is not None and str(vb_old).lower() != expected_vb_sha256:
        return False
    if stamp.get("patched_dxe_count") != len(patch_table):
        return False

    stamp_files: dict[str, str] = {
        str(k): str(v).lower() for k, v in (stamp.get("files") or {}).items()
    }
    if not stamp_files:
        return False

    new_files: dict[str, str] = {}
    for drv_dir, guid_l, rel_inf in manifest["dxe_specs"]:
        inf_posix = PurePosixPath(rel_inf).as_posix()
        inf_rel = f"Binaries/{inf_posix}"
        mod_dir_rel = PurePosixPath(inf_rel).parent.as_posix()
        stem = PurePosixPath(rel_inf).stem
        efi_rel = f"{mod_dir_rel}/{stem}.efi"
        depex_rel = f"{mod_dir_rel}/{stem}.depex"
        if efi_rel not in stamp_files or inf_rel not in stamp_files:
            return False
        if drv_dir in patch_table:
            if drv_dir not in patched_sha_map or stamp_files[efi_rel] != patched_sha_map[drv_dir]:
                return False
        has_depex = depex_rel in stamp_files
        exp_inf_sha = sha256_bytes(generate_inf_text(stem, guid_l, has_depex).encode("utf-8"))
        if stamp_files[inf_rel] != exp_inf_sha:
            return False
        new_files[efi_rel] = stamp_files[efi_rel]
        if has_depex:
            new_files[depex_rel] = stamp_files[depex_rel]
        new_files[inf_rel] = stamp_files[inf_rel]

    raw_names: set[str] = set()
    for _fguid, _ui_name, raw_rel, _where in manifest["freeform_specs"]:
        r_rel = f"Binaries/RawFiles/{raw_rel}"
        if r_rel not in stamp_files:
            return False
        new_files[r_rel] = stamp_files[r_rel]
        raw_names.add(raw_rel)

    if "uefiplat.cfg" not in raw_names or any(r not in raw_names for r in required_raw_files):
        return False
    if isinstance(expected_raw_count, int) and len(raw_names) != expected_raw_count:
        return False

    if rel_dtb_out is not None:
        dtb_rel = PurePosixPath(rel_dtb_out).as_posix()
        if str(stamp.get("android_dtb_sha256") or "").lower() != expected_dtb_sha256:
            return False
        if dtb_rel not in stamp_files or stamp_files[dtb_rel] != expected_dtb_sha256:
            return False
        new_files[dtb_rel] = stamp_files[dtb_rel]

    for rel_str, exp_sha in new_files.items():
        fpath = out_dir / Path(rel_str)
        if not fpath.is_file() or sha256_bytes(fpath.read_bytes()) != exp_sha:
            return False

    disk_rels: set[str] = set()
    for sub_name in ("Binaries", "DeviceTreeBlob"):
        sub_dir = out_dir / sub_name
        if sub_dir.is_dir():
            for item in sub_dir.rglob("*"):
                if item.is_file():
                    disk_rels.add(item.relative_to(out_dir).as_posix())

    extra_rels = (set(stamp_files.keys()) | disk_rels) - set(new_files.keys())
    if not extra_rels:
        return False

    omitted_guids = {normalize_guid(g) for g in (vcfg.get("omitted_dxe_guids") or [])}
    dirs_to_prune: set[Path] = set()
    for extra_rel in extra_rels:
        parts = PurePosixPath(extra_rel).parts
        if len(parts) != 5 or parts[:3] != ("Binaries", "QcomPkg", "Drivers"):
            return False
        drv_dir, fname = parts[3], parts[4]
        f_p = PurePosixPath(fname)
        if f_p.suffix.lower() not in (".efi", ".depex", ".inf"):
            return False
        try:
            guid_l = resolve_driver_guid(
                f"QcomPkg/Drivers/{drv_dir}/{f_p.stem}.inf", drv_dir, cfg, catalog
            )
        except ValueError:
            return False
        if guid_l not in omitted_guids:
            return False
        dirs_to_prune.add(out_dir / "Binaries" / "QcomPkg" / "Drivers" / drv_dir)

    for dpath in sorted(dirs_to_prune):
        if dpath.exists():
            shutil.rmtree(dpath)

    new_stamp = {
        "device_spec": device_spec,
        "baseline_version": baseline_version,
        "profile_extract_digest": compute_profile_extract_digest(cfg, manifest),
        "uefi_elf_sha256": stamp.get("uefi_elf_sha256"),
        "vendor_boot_sha256": stamp.get("vendor_boot_sha256"),
        "android_dtb_sha256": stamp.get("android_dtb_sha256"),
        "stock_dxe_count": len(manifest["dxe_specs"]),
        "patched_dxe_count": len(patch_table),
        "raw_files_count": len(raw_names),
        "files": new_files,
    }
    stamp_path.write_text(
        json.dumps(new_stamp, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    return is_cache_valid(out_dir, cfg, manifest)


def write_deterministic_seed_archive(
    seed_out: Path,
    device_spec: str,
    baseline_version: str,
    uefi_raw: bytes,
    stock_dtb_raw: bytes | None,
) -> dict:
    """Export minimal unpatched stock inputs (uefi.elf + stock_dtb.dtb) as a deterministic tar archive."""
    name_l = seed_out.name.lower()
    if name_l.endswith(".tar.xz"):
        comp_kind = "xz"
    elif name_l.endswith((".tar.gz", ".tgz")):
        comp_kind = "gz"
    elif name_l.endswith(".tar"):
        comp_kind = "tar"
    else:
        raise ValueError(
            f"Unsupported --export-seed extension for {seed_out} "
            f"(expected .tar.xz, .tar.gz, .tgz, or .tar)"
        )

    uefi_sha = sha256_bytes(uefi_raw)
    manifest_obj: dict[str, object] = {
        "format_version": 1,
        "device_spec": device_spec,
        "baseline_version": baseline_version,
        "uefi_elf_sha256": uefi_sha,
        "uefi_elf_size": len(uefi_raw),
    }
    members: list[tuple[str, bytes]] = [("uefi.elf", uefi_raw)]
    if stock_dtb_raw is not None:
        dtb_sha = sha256_bytes(stock_dtb_raw)
        manifest_obj["android_dtb_sha256"] = dtb_sha
        manifest_obj["android_dtb_size"] = len(stock_dtb_raw)
        members.append(("stock_dtb.dtb", stock_dtb_raw))
    manifest_bytes = (json.dumps(manifest_obj, indent=2) + "\n").encode("utf-8")
    members.append(("seed_manifest.json", manifest_bytes))

    tar_buf = io.BytesIO()
    with tarfile.open(fileobj=tar_buf, mode="w", format=tarfile.PAX_FORMAT) as tf:
        for arcname, payload in members:
            ti = tarfile.TarInfo(name=arcname)
            ti.size = len(payload)
            ti.mtime = 0
            ti.mode = 0o644
            ti.uid = 0
            ti.gid = 0
            ti.uname = ""
            ti.gname = ""
            tf.addfile(ti, io.BytesIO(payload))
    raw_tar = tar_buf.getvalue()

    if comp_kind == "xz":
        archive_bytes = lzma.compress(raw_tar, format=lzma.FORMAT_XZ, preset=6)
    elif comp_kind == "gz":
        archive_bytes = gzip.compress(raw_tar, compresslevel=9, mtime=0)
    else:
        archive_bytes = raw_tar

    seed_out.parent.mkdir(parents=True, exist_ok=True)
    seed_out.write_bytes(archive_bytes)
    return {
        "path": str(seed_out),
        "size_bytes": len(archive_bytes),
        "sha256": sha256_bytes(archive_bytes),
    }


def extract_device_bundle(
    device_spec: str,
    firmware_source: Path | str | None,
    out_dir: Path | None = None,
    skip_if_cached: bool = False,
    export_seed: Path | None = None,
    payload_workers: int = payload_extract.DEFAULT_WORKERS,
    payload_full_vendor_boot: bool = False,
    proxy: str | None = None,
    no_proxy: bool = False,
) -> dict:
    cfg = device_config.load_device_spec(device_spec)
    ext_cfg = cfg.get("firmware_extract")
    if not ext_cfg:
        raise ValueError(
            f"Device profile {device_spec} ({cfg['_config_path']}) does not declare 'firmware_extract'"
        )

    catalog = load_qcom_guid_catalog()
    manifest = load_device_overlay_manifest(cfg, catalog)
    resolved_out = out_dir or (ROOT / "extracted" / cfg["soc"] / cfg["device"])

    vcfg = cfg["verify"]
    baseline_version = str(ext_cfg.get("baseline_version") or "").strip()
    if not baseline_version:
        raise ValueError(f"{cfg['_config_path']}: firmware_extract.baseline_version is required")

    expected_uefi_sha256 = ext_cfg.get("uefi_elf_sha256")
    if not expected_uefi_sha256:
        raise ValueError(f"{cfg['_config_path']}: firmware_extract.uefi_elf_sha256 is required")

    expected_vb_sha256 = ext_cfg.get("vendor_boot_sha256")
    target_dtb_model = ext_cfg.get("android_dtb_model")
    expected_dtb_sha256 = ext_cfg.get("android_dtb_sha256")
    expected_raw_count = ext_cfg.get("expected_raw_files_count")
    source_sha_map = ext_cfg.get("source_dxe_sha256") or {}
    patched_sha_map: dict[str, str] = dict(ext_cfg.get("patched_dxe_sha256") or {})
    patch_table: dict[str, list] = dict(vcfg.get("dxe_binary_patches") or {})
    validate_device_patch_table(cfg)
    required_raw_files = list(vcfg.get("required_raw_files") or [])

    rel_dtb_out = resolve_intermediate_dtb_relpath(cfg)
    if rel_dtb_out is not None and not expected_dtb_sha256:
        raise ValueError(
            f"{cfg['_config_path']}: firmware_extract.android_dtb_sha256 is required when "
            f"bootimg.intermediate_dtb is configured"
        )

    active_drv_dirs = {drv_dir for drv_dir, _, _ in manifest["dxe_specs"]}
    if "source_dxe_sha256" in ext_cfg:
        if (not isinstance(source_sha_map, dict) or set(source_sha_map) != set(patch_table)
                or any(not isinstance(v, str) or not re.fullmatch(r"[a-fA-F0-9]{64}", v)
                       for v in source_sha_map.values())):
            raise ValueError("source_dxe_sha256 must give a SHA-256 for each patched driver")
    unknown_patch_keys = sorted((set(patch_table) | set(patched_sha_map)) - active_drv_dirs)
    if unknown_patch_keys:
        raise ValueError(
            f"{cfg['_config_path']}: patch/hash keys {unknown_patch_keys} do not match any active "
            f"binary driver directory in {manifest['dsc_path']}"
        )

    if export_seed is not None and firmware_source is None:
        raise FileNotFoundError(
            "--export-seed requires --firmware pointing to unpatched stock firmware or readback directory"
        )

    if export_seed is None and skip_if_cached:
        if is_cache_valid(resolved_out, cfg, manifest):
            return {
                "status": "cached",
                "device_spec": device_spec,
                "baseline_version": baseline_version,
                "out_dir": str(resolved_out),
            }
        if firmware_source is None and try_reconcile_subset_cache(
            out_dir=resolved_out,
            device_spec=device_spec,
            cfg=cfg,
            manifest=manifest,
            catalog=catalog,
        ):
            return {
                "status": "cached",
                "device_spec": device_spec,
                "baseline_version": baseline_version,
                "out_dir": str(resolved_out),
            }

    if firmware_source is None:
        raise FileNotFoundError(
            f"No valid cached middleware in {resolved_out}; pass --firmware "
            f"pointing to stock firmware {baseline_version} (.tgz/.tar.xz/.zip, seed archive, or directory)."
        )

    inputs = load_firmware_inputs(
        firmware_source,
        need_dtb=rel_dtb_out is not None,
        expected_uefi_sha256=expected_uefi_sha256,
        target_dtb_model=target_dtb_model,
        payload_workers=payload_workers,
        payload_full_vendor_boot=payload_full_vendor_boot,
        proxy=proxy,
        no_proxy=no_proxy,
    )
    uefi_raw: bytes = inputs["uefi_raw"]
    uefi_label: str = inputs["uefi_label"]
    uefi_sha = sha256_bytes(uefi_raw)

    if uefi_sha != expected_uefi_sha256.lower():
        raise BaselineMismatchError(
            f"{uefi_label} SHA-256 mismatch against locked baseline {baseline_version} "
            f"(got {uefi_sha}, expected {expected_uefi_sha256.lower()}). "
            f"Cross-version heuristic patching is intentionally disabled; "
            f"please supply unmodified stock firmware {baseline_version}."
        )

    vb_sha: str | None = None
    target_dtb_bytes: bytes | None = None
    if rel_dtb_out is not None:
        dtb_label = f"{firmware_source}:{inputs['dtb_label']}"
        if inputs["dtb_kind"] == "stock_dtb":
            target_dtb_bytes = validate_single_dtb(
                inputs["dtb_input_raw"],
                target_model=target_dtb_model,
                expected_dtb_sha256=expected_dtb_sha256,
                baseline_version=baseline_version,
                source_label=dtb_label,
            )
        else:
            vb_raw = inputs["dtb_input_raw"]
            vb_sha = sha256_bytes(vb_raw)
            if expected_vb_sha256 and vb_sha != expected_vb_sha256.lower():
                raise BaselineMismatchError(
                    f"{inputs['dtb_label']} SHA-256 mismatch against locked baseline {baseline_version} "
                    f"(got {vb_sha}, expected {expected_vb_sha256.lower()}). "
                    f"Please supply unmodified stock firmware {baseline_version}."
                )
            target_dtb_bytes = extract_vendor_boot_target_dtb(
                vb_raw,
                target_model=target_dtb_model,
                expected_dtb_sha256=expected_dtb_sha256,
                baseline_version=baseline_version,
                source_label=dtb_label,
            )

    entries = parse_fvs(uefi_raw, "outer")
    by_guid: dict[str, dict] = {}
    freeform_by_key: dict[tuple[str, str], list[dict]] = {}
    for ent in entries:
        by_guid.setdefault(ent["guid"], ent)
        if ent["type"] == 0x02 and ent["ui"]:
            freeform_by_key.setdefault((ent["guid"], ent["ui"]), []).append(ent)

    # Clean previous extracted subtrees to guarantee zero stale leftovers on profile changes
    if resolved_out.exists():
        for sub_name in ("Binaries", "DeviceTreeBlob", "ACPI"):
            sub_p = resolved_out / sub_name
            if sub_p.exists():
                shutil.rmtree(sub_p)
        stamp_old = resolved_out / STAMP_FILENAME
        if stamp_old.is_file():
            stamp_old.unlink()
    resolved_out.mkdir(parents=True, exist_ok=True)

    bin_dir = resolved_out / "Binaries"
    raw_dir = bin_dir / "RawFiles"
    applied_patches: dict[str, list[dict]] = {}
    written_files: dict[str, str] = {}

    def _record_write(path: Path, content: bytes) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        written_files[path.relative_to(resolved_out).as_posix()] = sha256_bytes(content)

    # 1. Extract and strictly patch binary DXE drivers declared in DXE.dsc.inc
    for drv_dir, guid_l, rel_inf in manifest["dxe_specs"]:
        ent = by_guid.get(guid_l)
        if ent is None:
            raise BaselineMismatchError(
                f"Missing stock DXE {drv_dir} ({guid_l}) in {firmware_source}:{uefi_label}; "
                f"requires {baseline_version}"
            )
        pe = next((b for st, b in ent["sections"] if st == 0x10), None)
        depex = next((b for st, b in ent["sections"] if st == 0x13), None)
        if pe is None:
            raise BaselineMismatchError(
                f"Stock DXE {drv_dir} ({guid_l}) has no PE32 section in {uefi_label}"
            )

        patched_pe, recs = apply_strict_configured_patches(
            drv_name=drv_dir,
            pe_bytes=pe,
            patch_specs=patch_table.get(drv_dir, []),
            expected_source_sha256=source_sha_map.get(drv_dir),
            expected_patched_sha256=patched_sha_map.get(drv_dir),
            baseline_version=baseline_version,
            cfg=cfg,
        )
        if recs:
            applied_patches[drv_dir] = recs

        inf_abs = bin_dir / Path(rel_inf)
        base_name = inf_abs.stem
        _record_write(inf_abs.parent / f"{base_name}.efi", patched_pe)
        if depex is not None:
            _record_write(inf_abs.parent / f"{base_name}.depex", depex)
        _record_write(
            inf_abs,
            generate_inf_text(base_name, guid_l, depex is not None).encode("utf-8"),
        )

    # 2. Extract FREEFORM RawFiles declared in DXE.inc (+ outer uefiplat.cfg)
    extracted_raw_names: set[str] = set()
    for fguid, ui_name, raw_rel, where_pref in manifest["freeform_specs"]:
        cands = freeform_by_key.get((fguid, ui_name)) or []
        if where_pref == "inner":
            cands = [c for c in cands if c["where"] == "inner"] or cands
        ent = cands[0] if cands else None
        if ent is None:
            raise BaselineMismatchError(
                f"Missing FREEFORM RawFile {ui_name!r} ({fguid}) in {firmware_source}:{uefi_label}; "
                f"requires {baseline_version}"
            )
        raw_b = next((b for st, b in ent["sections"] if st == 0x19), None)
        if raw_b is None:
            raise BaselineMismatchError(
                f"FREEFORM RawFile {ui_name!r} ({fguid}) has no RAW section in {uefi_label}"
            )
        _record_write(raw_dir / raw_rel, raw_b)
        extracted_raw_names.add(raw_rel)

    missing_req_raw = [r for r in required_raw_files if r not in extracted_raw_names]
    if "uefiplat.cfg" not in extracted_raw_names or missing_req_raw:
        raise BaselineMismatchError(
            f"Missing required RawFiles in {firmware_source}: {missing_req_raw} "
            f"(requires {baseline_version})"
        )
    if isinstance(expected_raw_count, int) and len(extracted_raw_names) != expected_raw_count:
        raise BaselineMismatchError(
            f"RawFiles count mismatch ({len(extracted_raw_names)} != expected {expected_raw_count}) "
            f"against locked baseline {baseline_version}"
        )

    # 3. Write verified Android kernel DTB (ACPI/DSDT.aml and Linux minimal FDT stubs live in src_overlay)
    if rel_dtb_out is not None and target_dtb_bytes is not None:
        _record_write(resolved_out / Path(rel_dtb_out), target_dtb_bytes)

    stamp = {
        "device_spec": device_spec,
        "baseline_version": baseline_version,
        "profile_extract_digest": compute_profile_extract_digest(cfg, manifest),
        "uefi_elf_sha256": uefi_sha,
        "vendor_boot_sha256": vb_sha,
        "android_dtb_sha256": sha256_bytes(target_dtb_bytes) if target_dtb_bytes is not None else None,
        "stock_dxe_count": len(manifest["dxe_specs"]),
        "patched_dxe_count": len(applied_patches),
        "raw_files_count": len(extracted_raw_names),
        "files": written_files,
    }
    (resolved_out / STAMP_FILENAME).write_text(
        json.dumps(stamp, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    seed_info: dict | None = None
    if export_seed is not None:
        seed_info = write_deterministic_seed_archive(
            seed_out=export_seed,
            device_spec=device_spec,
            baseline_version=baseline_version,
            uefi_raw=uefi_raw,
            stock_dtb_raw=target_dtb_bytes,
        )

    return {
        "status": "extracted",
        "device_spec": device_spec,
        "baseline_version": baseline_version,
        "out_dir": str(resolved_out),
        "stock_dxe_count": len(manifest["dxe_specs"]),
        "patched_dxe_count": len(applied_patches),
        "raw_files_count": len(extracted_raw_names),
        "dtb_source_kind": inputs["dtb_kind"],
        "seed": seed_info,
    }


def list_extractable_devices() -> list[str]:
    out: list[str] = []
    for spec in device_config.list_device_specs(include_analysis=True, include_experimental=True):
        cfg = device_config.load_device_spec(spec)
        if cfg.get("firmware_extract"):
            out.append(spec)
    return out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--list-devices",
        action="store_true",
        help="List all configured <soc>/<device> profiles with declarative firmware_extract rules",
    )
    parser.add_argument(
        "--device",
        "--device-spec",
        dest="device_spec",
        default="",
        help="Target device profile spec '<soc>/<device>' (e.g. sm8750/lenovo-tb522)",
    )
    parser.add_argument(
        "--firmware",
        "--firmware-dir",
        dest="firmware_source",
        default="",
        help=(
            "Path or HTTP(S) URL to stock firmware: Fastboot/Factory ROM archive (.tgz / .tar.* / .zip), "
            "Android A/B OTA payload package (remote URL, local OTA .zip, or payload.bin), "
            "minimal cloud seed archive (.tar.xz), or unpacked ROM / 9008 readback directory"
        ),
    )
    parser.add_argument(
        "--out-dir",
        default="",
        help="Untracked local middleware output directory (default: extracted/<soc>/<device>)",
    )
    parser.add_argument(
        "--skip-if-cached",
        action="store_true",
        help="Skip extraction if local cached middleware matches the current device profile + .inc stamp",
    )
    parser.add_argument(
        "--export-seed",
        default="",
        help=(
            "After full baseline and patch verification passes, export a deterministic minimal "
            "unpatched seed archive (uefi.elf + stock_dtb.dtb) to this .tar.xz / .tar.gz path"
        ),
    )
    parser.add_argument(
        "--payload-workers",
        type=int,
        default=payload_extract.DEFAULT_WORKERS,
        help=(
            f"Parallel HTTP Range workers when --firmware is a remote OTA payload URL "
            f"(default: {payload_extract.DEFAULT_WORKERS})"
        ),
    )
    parser.add_argument(
        "--payload-full-vendor-boot",
        action="store_true",
        help=(
            "When --firmware is a payload OTA source, download the full vendor_boot.img "
            "(also verifying vendor_boot_sha256) instead of sparse DTB extraction"
        ),
    )
    parser.add_argument(
        "--proxy",
        default="",
        help="Optional HTTP/HTTPS proxy URL for remote OTA payload URLs",
    )
    parser.add_argument(
        "--no-proxy",
        action="store_true",
        help="Bypass HTTP_PROXY / HTTPS_PROXY env vars for remote OTA payload URLs",
    )
    args = parser.parse_args(argv)

    if args.list_devices:
        for spec in list_extractable_devices():
            cfg = device_config.load_device_spec(spec)
            ext = cfg["firmware_extract"]
            seed_name = ext.get("seed_asset") or f"{cfg['soc']}-{cfg['device']}.tar.xz"
            print(f"{spec}\tbaseline={ext.get('baseline_version')}\tseed={seed_name}")
        return 0

    if not args.device_spec.strip():
        print(
            "[extract_dxe] ERROR: --device <soc>/<device> is required (or pass --list-devices)",
            file=sys.stderr,
        )
        return 1

    try:
        cfg = device_config.load_device_spec(args.device_spec)
    except (FileNotFoundError, ValueError) as exc:
        print(f"[extract_dxe] ERROR: {exc}", file=sys.stderr)
        return 1

    out_dir = (
        Path(args.out_dir)
        if args.out_dir.strip()
        else (ROOT / "extracted" / cfg["soc"] / cfg["device"])
    )
    fw_raw = args.firmware_source.strip()
    fw_src: Path | str | None
    if not fw_raw:
        fw_src = None
    elif payload_extract.is_http_url(fw_raw):
        fw_src = fw_raw
    else:
        fw_src = Path(fw_raw)
    seed_out = Path(args.export_seed) if args.export_seed.strip() else None

    try:
        res = extract_device_bundle(
            device_spec=args.device_spec.strip(),
            firmware_source=fw_src,
            out_dir=out_dir,
            skip_if_cached=args.skip_if_cached,
            export_seed=seed_out,
            payload_workers=args.payload_workers,
            payload_full_vendor_boot=args.payload_full_vendor_boot,
            proxy=args.proxy.strip() or None,
            no_proxy=args.no_proxy,
        )
    except BaselineMismatchError as exc:
        print(f"[extract_dxe] ERROR (Baseline Mismatch): {exc}", file=sys.stderr)
        return 2
    except (FileNotFoundError, ValueError, payload_extract.PayloadExtractError) as exc:
        print(f"[extract_dxe] ERROR: {exc}", file=sys.stderr)
        return 1

    if res["status"] == "cached":
        print(
            f"[extract_dxe] Cached middleware up-to-date for {res['device_spec']} "
            f"({res['baseline_version']}): {res['out_dir']} (skipping extraction)"
        )
    else:
        print(
            f"[extract_dxe] Extracted {res['stock_dxe_count']} stock DXEs "
            f"({res['patched_dxe_count']} patched strictly by config) + {res['raw_files_count']} RawFiles "
            f"+ verified DTB ({res['dtb_source_kind']}) for {res['device_spec']} "
            f"({res['baseline_version']}) -> {res['out_dir']}"
        )
        if res["seed"]:
            seed = res["seed"]
            print(
                f"[extract_dxe] Exported deterministic unpatched seed archive: {seed['path']} "
                f"({seed['size_bytes'] / (1024 * 1024):.2f} MiB, sha256={seed['sha256']})"
            )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
