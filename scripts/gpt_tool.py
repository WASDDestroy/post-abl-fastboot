#!/usr/bin/env python3
"""Parse, verify, diff, repair, and patch Qualcomm UFS/eMMC GPT images (GPT4).

Designed for Qualcomm SM8750 / SM8475 LUN4 GPT inspection, CRC32 repair,
zero-hole NO_AVB partition renaming (renaming vbmeta_a -> xbmeta_a and, when
present, pvmfw_a/b -> qvmfw_a/b while keeping all GPT entries contiguous and
eliminating dangerous mid-array zero holes), and lossless restoration back to
stock partition names.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
import sys
import uuid
import xml.etree.ElementTree as ET
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Any

GPT_SIGNATURE = b"EFI PART"
GPT_HEADER_FMT = "<8sIIIIQQQQ16sQIII"
GPT_HEADER_SIZE = 92
GPT_ENTRY_FMT = "<16s16sQQQ72s"
GPT_ENTRY_MIN_SIZE = 128

# Qualcomm PartitionTableUpdate.h A/B attribute bit positions
PART_ATT_PRIORITY_BIT = 48
PART_ATT_ACTIVE_BIT = 50
PART_ATT_MAX_RETRY_CNT_BIT = 51
PART_ATT_SUCCESS_BIT = 54
PART_ATT_UNBOOTABLE_BIT = 55
PART_ATT_READONLY_BIT = 60

PART_ATT_PRIORITY_MASK = 0x3 << PART_ATT_PRIORITY_BIT
PART_ATT_ACTIVE_MASK = 0x1 << PART_ATT_ACTIVE_BIT
PART_ATT_RETRY_MASK = 0x7 << PART_ATT_MAX_RETRY_CNT_BIT
PART_ATT_SUCCESS_MASK = 0x1 << PART_ATT_SUCCESS_BIT
PART_ATT_UNBOOTABLE_MASK = 0x1 << PART_ATT_UNBOOTABLE_BIT
PART_ATT_AB_ALL_MASK = 0xFF << PART_ATT_PRIORITY_BIT

# Known Qualcomm LUN4 raw (little-endian on-disk) TypeGUIDs
INACTIVE_TYPE_GUID = bytes.fromhex("d46c0377d503bb428ed137e5a88baa34")
VBMETA_ACTIVE_TYPE_GUID = bytes.fromhex("d6157a4b2c32ac42811088b7da0c5d77")

NOAVB_RENAME_PAIRS: tuple[tuple[str, str], ...] = (
    ("vbmeta_a", "xbmeta_a"),
    ("pvmfw_a", "qvmfw_a"),
    ("pvmfw_b", "qvmfw_b"),
)
NOAVB_RESTORE_PAIRS: tuple[tuple[str, str], ...] = (
    ("xbmeta_a", "vbmeta_a"),
    ("qvmfw_a", "pvmfw_a"),
    ("qvmfw_b", "pvmfw_b"),
)


def encode_gpt_name(name: str) -> bytes:
    raw = name.encode("utf-16le")
    if len(raw) > 72:
        raise ValueError(f"GPT partition name too long (>36 UTF-16 chars): {name!r}")
    return raw + b"\x00" * (72 - len(raw))


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def format_guid_le(raw: bytes) -> str:
    return str(uuid.UUID(bytes_le=raw))


def decode_ab_attrs(attrs: int) -> dict[str, Any]:
    return {
        "raw_hex": f"0x{attrs:016x}",
        "priority": (attrs >> PART_ATT_PRIORITY_BIT) & 0x3,
        "active": bool((attrs >> PART_ATT_ACTIVE_BIT) & 0x1),
        "retry_count": (attrs >> PART_ATT_MAX_RETRY_CNT_BIT) & 0x7,
        "successful": bool((attrs >> PART_ATT_SUCCESS_BIT) & 0x1),
        "unbootable": bool((attrs >> PART_ATT_UNBOOTABLE_BIT) & 0x1),
        "readonly": bool((attrs >> PART_ATT_READONLY_BIT) & 0x1),
        "required": bool(attrs & 0x1),
    }


@dataclass
class GptEntry:
    index: int
    type_guid: bytes
    unique_guid: bytes
    first_lba: int
    last_lba: int
    attrs: int
    name_raw: bytes
    extra: bytes

    @property
    def is_empty(self) -> bool:
        return self.type_guid == b"\x00" * 16 and self.name == ""

    @property
    def name(self) -> str:
        return self.name_raw.decode("utf-16le", errors="replace").split("\x00", 1)[0]

    @property
    def sectors(self) -> int:
        if self.last_lba < self.first_lba:
            return 0
        return self.last_lba - self.first_lba + 1

    def to_bytes(self, entry_size: int) -> bytes:
        base = struct.pack(
            GPT_ENTRY_FMT,
            self.type_guid,
            self.unique_guid,
            self.first_lba,
            self.last_lba,
            self.attrs,
            self.name_raw,
        )
        if entry_size > GPT_ENTRY_MIN_SIZE:
            pad = self.extra[: entry_size - GPT_ENTRY_MIN_SIZE]
            if len(pad) < entry_size - GPT_ENTRY_MIN_SIZE:
                pad += b"\x00" * (entry_size - GPT_ENTRY_MIN_SIZE - len(pad))
            return base + pad
        return base[:entry_size]

    def rename(self, new_name: str) -> None:
        self.name_raw = encode_gpt_name(new_name)

    def copy(self) -> "GptEntry":
        return GptEntry(
            index=self.index,
            type_guid=self.type_guid,
            unique_guid=self.unique_guid,
            first_lba=self.first_lba,
            last_lba=self.last_lba,
            attrs=self.attrs,
            name_raw=self.name_raw,
            extra=self.extra,
        )


@dataclass
class GptImage:
    kind: str  # "main" or "backup"
    sector_size: int
    pmbr_sector: bytes  # empty for backup
    signature: bytes
    revision: int
    header_size: int
    header_crc32: int
    reserved: int
    current_lba: int
    backup_lba: int
    first_usable_lba: int
    last_usable_lba: int
    disk_guid: bytes
    part_entry_lba: int
    num_part_entries: int
    part_entry_size: int
    part_array_crc32: int
    header_tail: bytes
    entries: list[GptEntry]
    array_trailing_padding: bytes
    raw_size: int

    def clone(self) -> "GptImage":
        return GptImage(
            kind=self.kind,
            sector_size=self.sector_size,
            pmbr_sector=self.pmbr_sector,
            signature=self.signature,
            revision=self.revision,
            header_size=self.header_size,
            header_crc32=self.header_crc32,
            reserved=self.reserved,
            current_lba=self.current_lba,
            backup_lba=self.backup_lba,
            first_usable_lba=self.first_usable_lba,
            last_usable_lba=self.last_usable_lba,
            disk_guid=self.disk_guid,
            part_entry_lba=self.part_entry_lba,
            num_part_entries=self.num_part_entries,
            part_entry_size=self.part_entry_size,
            part_array_crc32=self.part_array_crc32,
            header_tail=self.header_tail,
            entries=[e.copy() for e in self.entries],
            array_trailing_padding=self.array_trailing_padding,
            raw_size=self.raw_size,
        )

    def pack_entries(self) -> bytes:
        return b"".join(e.to_bytes(self.part_entry_size) for e in self.entries)

    def calc_part_array_crc32(self) -> int:
        return zlib.crc32(self.pack_entries()) & 0xFFFFFFFF

    def pack_header(self, crc_override: int | None = None) -> bytes:
        crc_val = self.header_crc32 if crc_override is None else crc_override
        hdr = struct.pack(
            GPT_HEADER_FMT,
            self.signature,
            self.revision,
            self.header_size,
            crc_val,
            self.reserved,
            self.current_lba,
            self.backup_lba,
            self.first_usable_lba,
            self.last_usable_lba,
            self.disk_guid,
            self.part_entry_lba,
            self.num_part_entries,
            self.part_entry_size,
            self.part_array_crc32,
        )
        full = hdr + self.header_tail
        if len(full) < self.header_size:
            full += b"\x00" * (self.header_size - len(full))
        return full[: self.header_size]

    def calc_header_crc32(self) -> int:
        return zlib.crc32(self.pack_header(crc_override=0)) & 0xFFFFFFFF

    def recompute_crcs(self) -> None:
        self.part_array_crc32 = self.calc_part_array_crc32()
        self.header_crc32 = self.calc_header_crc32()

    def serialize(self) -> bytes:
        hdr_sector = self.pack_header()
        if len(hdr_sector) < self.sector_size:
            hdr_sector += b"\x00" * (self.sector_size - len(hdr_sector))
        arr_bytes = self.pack_entries() + self.array_trailing_padding
        if self.kind == "main":
            pmbr = self.pmbr_sector
            if len(pmbr) < self.sector_size:
                pmbr += b"\x00" * (self.sector_size - len(pmbr))
            return pmbr[: self.sector_size] + hdr_sector[: self.sector_size] + arr_bytes
        return arr_bytes + hdr_sector[: self.sector_size]

    def build_backup_image(self) -> "GptImage":
        if self.kind == "backup":
            b = self.clone()
            b.recompute_crcs()
            return b
        arr_bytes_len = self.num_part_entries * self.part_entry_size
        if self.backup_lba > self.last_usable_lba + 1:
            arr_sectors = self.backup_lba - self.last_usable_lba - 1
        else:
            arr_sectors = (arr_bytes_len + self.sector_size - 1) // self.sector_size
        total_arr_bytes = arr_sectors * self.sector_size
        trailing_len = max(0, total_arr_bytes - arr_bytes_len)
        backup = self.clone()
        backup.kind = "backup"
        backup.pmbr_sector = b""
        backup.current_lba = self.backup_lba
        backup.backup_lba = self.current_lba
        backup.part_entry_lba = self.backup_lba - arr_sectors
        backup.array_trailing_padding = b"\x00" * trailing_len
        backup.raw_size = total_arr_bytes + self.sector_size
        backup.recompute_crcs()
        return backup

    def find_entry(self, name: str) -> GptEntry | None:
        for e in self.entries:
            if not e.is_empty and e.name == name:
                return e
        return None


def parse_gpt_bytes(data: bytes) -> GptImage:
    kind: str | None = None
    sector_size = 0
    for sec in (4096, 512):
        if len(data) >= sec * 3 and data[sec : sec + 8] == GPT_SIGNATURE:
            kind = "main"
            sector_size = sec
            break
    if kind is None:
        for sec in (4096, 512):
            if len(data) >= sec * 2 and data[-sec : -sec + 8] == GPT_SIGNATURE:
                kind = "backup"
                sector_size = sec
                break
    if kind is None:
        raise ValueError("Unable to locate 'EFI PART' signature for 4096-byte or 512-byte sectors.")

    if kind == "main":
        pmbr = data[:sector_size]
        hdr_off = sector_size
        arr_off = sector_size * 2
        arr_region_end = len(data)
    else:
        pmbr = b""
        hdr_off = len(data) - sector_size
        arr_off = 0
        arr_region_end = hdr_off

    hdr_raw = data[hdr_off : hdr_off + GPT_HEADER_SIZE]
    if len(hdr_raw) < GPT_HEADER_SIZE:
        raise ValueError("Truncated GPT header.")
    (
        signature,
        revision,
        header_size,
        header_crc32,
        reserved,
        current_lba,
        backup_lba,
        first_usable_lba,
        last_usable_lba,
        disk_guid,
        part_entry_lba,
        num_part_entries,
        part_entry_size,
        part_array_crc32,
    ) = struct.unpack(GPT_HEADER_FMT, hdr_raw)

    if header_size < GPT_HEADER_SIZE or header_size > sector_size:
        raise ValueError(f"Invalid GPT header_size={header_size} for sector_size={sector_size}.")
    if part_entry_size < GPT_ENTRY_MIN_SIZE or part_entry_size > 4096:
        raise ValueError(f"Invalid part_entry_size={part_entry_size}.")
    arr_len = num_part_entries * part_entry_size
    if arr_off + arr_len > arr_region_end:
        raise ValueError(
            f"Truncated partition array: need {arr_len} bytes at offset {arr_off}, have {arr_region_end - arr_off}."
        )

    header_tail = data[hdr_off + GPT_HEADER_SIZE : hdr_off + header_size]
    arr_raw = data[arr_off : arr_off + arr_len]
    trailing_pad = data[arr_off + arr_len : arr_region_end]

    entries: list[GptEntry] = []
    for idx in range(num_part_entries):
        raw_ent = arr_raw[idx * part_entry_size : (idx + 1) * part_entry_size]
        tguid, uguid, flba, llba, attrs, name_raw = struct.unpack(
            GPT_ENTRY_FMT, raw_ent[:GPT_ENTRY_MIN_SIZE]
        )
        entries.append(
            GptEntry(
                index=idx,
                type_guid=tguid,
                unique_guid=uguid,
                first_lba=flba,
                last_lba=llba,
                attrs=attrs,
                name_raw=name_raw,
                extra=raw_ent[GPT_ENTRY_MIN_SIZE:],
            )
        )

    return GptImage(
        kind=kind,
        sector_size=sector_size,
        pmbr_sector=pmbr,
        signature=signature,
        revision=revision,
        header_size=header_size,
        header_crc32=header_crc32,
        reserved=reserved,
        current_lba=current_lba,
        backup_lba=backup_lba,
        first_usable_lba=first_usable_lba,
        last_usable_lba=last_usable_lba,
        disk_guid=disk_guid,
        part_entry_lba=part_entry_lba,
        num_part_entries=num_part_entries,
        part_entry_size=part_entry_size,
        part_array_crc32=part_array_crc32,
        header_tail=header_tail,
        entries=entries,
        array_trailing_padding=trailing_pad,
        raw_size=len(data),
    )


def detect_active_slot(gpt: GptImage) -> tuple[str, str]:
    """Return (slot, source), where slot is 'a', 'b', 'both', or 'none'."""
    boot_a = gpt.find_entry("boot_a")
    boot_b = gpt.find_entry("boot_b")
    a_act = bool(boot_a and (boot_a.attrs & PART_ATT_ACTIVE_MASK))
    b_act = bool(boot_b and (boot_b.attrs & PART_ATT_ACTIVE_MASK))
    if a_act and b_act:
        return "both", "attributes"
    if a_act:
        return "a", "attributes"
    if b_act:
        return "b", "attributes"

    a_guid_active = bool(boot_a and boot_a.type_guid != INACTIVE_TYPE_GUID)
    b_guid_active = bool(boot_b and boot_b.type_guid != INACTIVE_TYPE_GUID)
    if a_guid_active and not b_guid_active:
        return "a", "type_guid"
    if b_guid_active and not a_guid_active:
        return "b", "type_guid"
    if a_guid_active and b_guid_active:
        return "both", "type_guid"
    return "none", "none"


def classify_layout(gpt: GptImage) -> str:
    present = {e.name for e in gpt.entries if not e.is_empty}
    has_vb_a = "vbmeta_a" in present
    has_vb_b = "vbmeta_b" in present
    has_xb_a = "xbmeta_a" in present
    has_pv_a = "pvmfw_a" in present
    has_pv_b = "pvmfw_b" in present
    has_qv_a = "qvmfw_a" in present
    has_qv_b = "qvmfw_b" in present
    if has_vb_a and not has_xb_a and not has_qv_a and not has_qv_b:
        return "stock"
    if (
        not has_vb_a
        and has_xb_a
        and has_vb_b
        and not has_pv_a
        and not has_pv_b
        and (has_qv_a == has_qv_b)
    ):
        return "noavb-rename"
    if not has_vb_a and not has_xb_a and has_vb_b:
        return "legacy-hole"
    return "other"


def is_unexpanded_last_parti(entry: GptEntry, gpt: GptImage) -> bool:
    return (
        entry.name == "last_parti"
        and entry.type_guid == b"\x00" * 16
        and entry.first_lba == gpt.last_usable_lba + 1
        and entry.last_lba == gpt.last_usable_lba
    )


def _compute_arr_sectors(gpt: GptImage) -> int:
    if gpt.backup_lba > gpt.last_usable_lba + 1:
        return gpt.backup_lba - gpt.last_usable_lba - 1
    arr_bytes = gpt.num_part_entries * gpt.part_entry_size
    return (arr_bytes + gpt.sector_size - 1) // gpt.sector_size


@dataclass
class PatchXmlInfo:
    path: Path
    xml_kind: str  # "patch" or "rawprogram"
    sector_size: int | None
    physical_partition_number: int | None
    disk_sectors: int | None
    disk_sectors_source: str
    has_symbolic_num_disk_sectors: bool
    backup_header_delta: int | None
    backup_array_delta: int | None
    last_usable_delta: int | None
    last_parti_delta: int | None
    last_parti_primary_byte_offset: int | None
    part_array_crc_len: int | None


_QCOM_NUM_DISK_RE = re.compile(r"^NUM_DISK_SECTORS(?:\s*-\s*(\d+)\.?)?$", re.IGNORECASE)
_QCOM_CRC32_RE = re.compile(r"^CRC32\([^,]+,\s*(\d+)\.?\)$", re.IGNORECASE)


def _parse_qcom_int(value: str) -> int | None:
    s = value.strip()
    if not s:
        return None
    if s.endswith(".") and not s.lower().startswith("0x"):
        s = s[:-1]
    try:
        if s.lower().startswith("0x"):
            return int(s, 16)
        if re.fullmatch(r"\d+", s):
            return int(s, 10)
    except ValueError:
        return None
    return None


def _parse_num_disk_sectors_delta(value: str) -> int | None:
    m = _QCOM_NUM_DISK_RE.match(value.strip())
    if not m:
        return None
    return int(m.group(1), 10) if m.group(1) is not None else 0


def _parse_crc32_len(value: str) -> int | None:
    m = _QCOM_CRC32_RE.match(value.strip())
    if not m:
        return None
    return int(m.group(1), 10)


def parse_patch_xml(xml_path: Path, arr_sectors: int) -> PatchXmlInfo:
    if not xml_path.is_file():
        raise ValueError(f"XML file not found: {xml_path}")
    try:
        tree = ET.parse(xml_path)
    except ET.ParseError as exc:
        raise ValueError(f"Malformed XML in {xml_path}: {exc}") from exc

    root = tree.getroot()
    tag = root.tag.split("}")[-1].lower()
    patch_elems = root.findall(".//patch")
    prog_elems = root.findall(".//program")

    sector_size: int | None = None
    phys_part: int | None = None
    has_symbolic = False
    candidates: list[tuple[int, str]] = []

    def _record_sector_size(raw_ss: str) -> int | None:
        nonlocal sector_size
        if not raw_ss:
            return None
        val = _parse_qcom_int(raw_ss)
        if val is None or val <= 0:
            raise ValueError(f"Invalid SECTOR_SIZE_IN_BYTES={raw_ss!r} in {xml_path}")
        if sector_size is not None and sector_size != val:
            raise ValueError(f"Conflicting SECTOR_SIZE_IN_BYTES ({sector_size} vs {val}) in {xml_path}")
        sector_size = val
        return val

    def _record_phys_part(raw_pp: str) -> int | None:
        nonlocal phys_part
        if not raw_pp:
            return None
        val = _parse_qcom_int(raw_pp)
        if val is not None and phys_part is None:
            phys_part = val
        return val

    backup_header_delta: int | None = None
    backup_array_delta: int | None = None
    last_usable_delta: int | None = None
    last_parti_delta: int | None = None
    last_parti_primary_byte_offset: int | None = None
    part_array_crc_len: int | None = None

    if tag == "patches" or (patch_elems and tag != "data"):
        xml_kind = "patch"
        if not patch_elems:
            raise ValueError(f"No <patch> entries found in {xml_path}")
        for elem in patch_elems:
            attr = elem.attrib
            ss = _record_sector_size(attr.get("SECTOR_SIZE_IN_BYTES", ""))
            _record_phys_part(attr.get("physical_partition_number", ""))

            filename = attr.get("filename", "")
            fn_lower = filename.lower()
            start_raw = attr.get("start_sector", "")
            val_raw = attr.get("value", "")
            what_lower = attr.get("what", "").lower()
            byte_off = _parse_qcom_int(attr.get("byte_offset", ""))
            size_bytes = _parse_qcom_int(attr.get("size_in_bytes", ""))
            start_int = _parse_qcom_int(start_raw)

            if "NUM_DISK_SECTORS" in start_raw.upper() or "NUM_DISK_SECTORS" in val_raw.upper():
                has_symbolic = True

            is_backup_target = "backup" in fn_lower or "backup header" in what_lower
            is_primary_hdr = start_int == 1 and not is_backup_target

            if is_primary_hdr and byte_off == 32:
                d = _parse_num_disk_sectors_delta(val_raw)
                if d is not None:
                    backup_header_delta = d
                else:
                    v = _parse_qcom_int(val_raw)
                    if v is not None:
                        candidates.append((v + 1, "patch.xml BackupGPT Header Location"))
            elif is_primary_hdr and byte_off == 48:
                d = _parse_num_disk_sectors_delta(val_raw)
                if d is not None:
                    last_usable_delta = d
                else:
                    v = _parse_qcom_int(val_raw)
                    if v is not None:
                        candidates.append((v + arr_sectors + 2, "patch.xml LastUseableLBA"))
            elif is_primary_hdr and byte_off == 88:
                crc_len = _parse_crc32_len(val_raw)
                if crc_len is not None:
                    part_array_crc_len = crc_len
            elif is_backup_target and byte_off == 24:
                d = _parse_num_disk_sectors_delta(val_raw)
                if d is not None:
                    backup_header_delta = d
                else:
                    v = _parse_qcom_int(val_raw)
                    if v is not None:
                        candidates.append((v + 1, "patch.xml Backup CurrentLBA"))
            elif is_backup_target and byte_off == 72:
                d = _parse_num_disk_sectors_delta(val_raw)
                if d is not None:
                    backup_array_delta = d
                else:
                    v = _parse_qcom_int(val_raw)
                    if v is not None:
                        candidates.append((v + arr_sectors + 1, "patch.xml Backup Partition Array Location"))
            elif (
                ("last_parti" in what_lower and "backup" not in what_lower and "backup" not in fn_lower)
                or (filename != "DISK" and not is_backup_target and start_int is not None and start_int >= 2 and size_bytes == 8)
            ):
                if ss is not None and start_int is not None and byte_off is not None:
                    offset = start_int * ss + byte_off
                    if last_parti_primary_byte_offset is None:
                        last_parti_primary_byte_offset = offset
                    elif last_parti_primary_byte_offset != offset:
                        raise ValueError(
                            f"Conflicting primary last_parti byte offset ({last_parti_primary_byte_offset} vs {offset}) in {xml_path}"
                        )
                d = _parse_num_disk_sectors_delta(val_raw)
                if d is not None:
                    last_parti_delta = d
                else:
                    v = _parse_qcom_int(val_raw)
                    if v is not None:
                        candidates.append((v + arr_sectors + 2, "patch.xml last_parti"))
    elif tag == "data" or prog_elems:
        xml_kind = "rawprogram"
        if not prog_elems:
            raise ValueError(f"No <program> entries found in {xml_path}")
        lun4_elems = [e for e in prog_elems if _parse_qcom_int(e.attrib.get("physical_partition_number", "")) == 4]
        target_elems = lun4_elems if lun4_elems else prog_elems
        for elem in target_elems:
            attr = elem.attrib
            _record_sector_size(attr.get("SECTOR_SIZE_IN_BYTES", ""))
            _record_phys_part(attr.get("physical_partition_number", ""))
            label = attr.get("label", "")
            start_raw = attr.get("start_sector", "")
            num_raw = attr.get("num_partition_sectors", "")
            if "NUM_DISK_SECTORS" in start_raw.upper() or "NUM_DISK_SECTORS" in num_raw.upper():
                has_symbolic = True
            start_int = _parse_qcom_int(start_raw)
            num_int = _parse_qcom_int(num_raw)
            if label == "BackupGPT" and start_int is not None and num_int is not None and num_int > 0:
                candidates.append((start_int + num_int, "rawprogram.xml BackupGPT"))
            elif label == "last_parti" and start_int is not None and num_int is not None and num_int > 0:
                candidates.append((start_int + num_int - 1 + arr_sectors + 2, "rawprogram.xml last_parti"))
    else:
        raise ValueError(f"Unsupported XML root tag <{root.tag}> in {xml_path} (expected <patches> or <data>).")

    disk_sectors: int | None = None
    disk_sectors_source = ""
    if candidates:
        unique_vals = {val for val, _ in candidates}
        if len(unique_vals) > 1:
            detail = ", ".join(f"{src}={val}" for val, src in candidates)
            raise ValueError(f"Conflicting disk_sectors values detected in {xml_path}: {detail}")
        disk_sectors, disk_sectors_source = candidates[0]

    return PatchXmlInfo(
        path=xml_path,
        xml_kind=xml_kind,
        sector_size=sector_size,
        physical_partition_number=phys_part,
        disk_sectors=disk_sectors,
        disk_sectors_source=disk_sectors_source,
        has_symbolic_num_disk_sectors=has_symbolic,
        backup_header_delta=backup_header_delta,
        backup_array_delta=backup_array_delta,
        last_usable_delta=last_usable_delta,
        last_parti_delta=last_parti_delta,
        last_parti_primary_byte_offset=last_parti_primary_byte_offset,
        part_array_crc_len=part_array_crc_len,
    )


def validate_patch_xml_against_gpt(info: PatchXmlInfo, gpt: GptImage) -> None:
    if info.sector_size is not None and info.sector_size != gpt.sector_size:
        raise ValueError(
            f"XML SECTOR_SIZE_IN_BYTES={info.sector_size} does not match GPT sector_size={gpt.sector_size}."
        )
    arr_bytes = gpt.num_part_entries * gpt.part_entry_size
    if info.part_array_crc_len is not None and info.part_array_crc_len != arr_bytes:
        raise ValueError(
            f"XML partition array CRC length={info.part_array_crc_len} does not match GPT array bytes={arr_bytes}."
        )
    arr_sectors = _compute_arr_sectors(gpt)
    if info.backup_header_delta is not None and info.backup_header_delta != 1:
        raise ValueError(
            f"XML backup header delta NUM_DISK_SECTORS-{info.backup_header_delta} does not match expected 1."
        )
    if info.backup_array_delta is not None and info.backup_array_delta != arr_sectors + 1:
        raise ValueError(
            f"XML backup array delta NUM_DISK_SECTORS-{info.backup_array_delta} does not match GPT arr_sectors+1={arr_sectors + 1}."
        )
    if info.last_usable_delta is not None and info.last_usable_delta != arr_sectors + 2:
        raise ValueError(
            f"XML LastUseableLBA delta NUM_DISK_SECTORS-{info.last_usable_delta} does not match GPT arr_sectors+2={arr_sectors + 2}."
        )
    if info.last_parti_primary_byte_offset is not None:
        lp = gpt.find_entry("last_parti")
        if lp is None:
            raise ValueError(
                f"XML targets primary last_parti at byte offset {info.last_parti_primary_byte_offset}, but GPT has no 'last_parti' entry."
            )
        expected_offset = 2 * gpt.sector_size + lp.index * gpt.part_entry_size + 40
        if expected_offset != info.last_parti_primary_byte_offset:
            raise ValueError(
                f"XML primary last_parti byte offset {info.last_parti_primary_byte_offset} does not match "
                f"GPT 'last_parti' index {lp.index} ending-LBA offset {expected_offset}."
            )


def verify_gpt(
    gpt: GptImage,
    expect_layout: str = "any",
    expect_slot: str = "any",
) -> dict[str, Any]:
    errors: list[str] = []
    warnings: list[str] = []

    if gpt.kind == "main":
        if len(gpt.pmbr_sector) < 512 or gpt.pmbr_sector[510:512] != b"\x55\xAA":
            errors.append("Protective MBR signature 0x55AA missing at offset 510.")
        if gpt.current_lba != 1:
            errors.append(f"Main GPT current_lba={gpt.current_lba} (expected 1).")
        if gpt.part_entry_lba != 2:
            errors.append(f"Main GPT part_entry_lba={gpt.part_entry_lba} (expected 2).")
    else:
        if gpt.backup_lba != 1:
            errors.append(f"Backup GPT backup_lba={gpt.backup_lba} (expected 1).")

    calc_pcrc = gpt.calc_part_array_crc32()
    if gpt.part_array_crc32 != calc_pcrc:
        errors.append(
            f"Partition array CRC32 mismatch: stored=0x{gpt.part_array_crc32:08x}, calc=0x{calc_pcrc:08x}."
        )

    calc_hcrc = gpt.calc_header_crc32()
    if gpt.header_crc32 != calc_hcrc:
        errors.append(
            f"Header CRC32 mismatch: stored=0x{gpt.header_crc32:08x}, calc=0x{calc_hcrc:08x}."
        )

    if gpt.first_usable_lba > gpt.last_usable_lba:
        errors.append(
            f"Invalid usable LBA range: first={gpt.first_usable_lba} > last={gpt.last_usable_lba}."
        )

    non_empty = [e for e in gpt.entries if not e.is_empty]
    seen_names: dict[str, int] = {}
    ranges: list[tuple[int, int, str, int]] = []
    for e in non_empty:
        if not e.name:
            errors.append(f"Entry {e.index} has non-zero TypeGUID but empty name.")
        elif e.name in seen_names:
            errors.append(f"Duplicate partition name '{e.name}' at indices {seen_names[e.name]} and {e.index}.")
        else:
            seen_names[e.name] = e.index

        if is_unexpanded_last_parti(e, gpt):
            warnings.append(
                f"Entry {e.index} ('last_parti') is an unexpanded Qualcomm factory placeholder "
                f"(LBA {e.first_lba}..{e.last_lba}); pass --disk-sectors <N> to expand it if flashing raw without patch4.xml."
            )
            continue

        if e.first_lba > e.last_lba:
            errors.append(f"Entry {e.index} ('{e.name}') has first_lba={e.first_lba} > last_lba={e.last_lba}.")
        if e.first_lba < gpt.first_usable_lba or e.last_lba > gpt.last_usable_lba:
            errors.append(
                f"Entry {e.index} ('{e.name}') LBA [{e.first_lba}, {e.last_lba}] outside usable [{gpt.first_usable_lba}, {gpt.last_usable_lba}]."
            )
        ranges.append((e.first_lba, e.last_lba, e.name, e.index))

    ranges.sort()
    for i in range(1, len(ranges)):
        prev_start, prev_end, prev_name, prev_idx = ranges[i - 1]
        cur_start, cur_end, cur_name, cur_idx = ranges[i]
        if cur_start <= prev_end:
            errors.append(
                f"Overlapping LBA range: [{prev_idx}:{prev_name} {prev_start}..{prev_end}] vs [{cur_idx}:{cur_name} {cur_start}..{cur_end}]."
            )

    active_slot, active_src = detect_active_slot(gpt)
    boot_a = gpt.find_entry("boot_a")
    boot_b = gpt.find_entry("boot_b")
    if boot_a and boot_b:
        if active_slot == "a":
            if boot_a.type_guid == INACTIVE_TYPE_GUID:
                errors.append("Active slot is 'a', but boot_a has INACTIVE TypeGUID.")
            if boot_b.type_guid != INACTIVE_TYPE_GUID:
                errors.append("Active slot is 'a', but boot_b does not have INACTIVE TypeGUID.")
        elif active_slot == "b":
            if boot_b.type_guid == INACTIVE_TYPE_GUID:
                errors.append("Active slot is 'b', but boot_b has INACTIVE TypeGUID.")
            if boot_a.type_guid != INACTIVE_TYPE_GUID:
                errors.append("Active slot is 'b', but boot_a does not have INACTIVE TypeGUID.")
        elif active_slot == "both":
            errors.append("Both boot_a and boot_b are marked ACTIVE simultaneously.")
        else:
            warnings.append("Neither boot_a nor boot_b is marked active.")

    if active_src == "type_guid":
        warnings.append("boot_a/boot_b have zeroed A/B attribute bits; active slot inferred from TypeGUID.")

    layout = classify_layout(gpt)
    vb_b = gpt.find_entry("vbmeta_b")
    xb_a = gpt.find_entry("xbmeta_a")
    hole_idx = has_mid_array_zero_hole(gpt)
    if hole_idx is not None:
        if layout == "noavb-rename":
            errors.append(
                f"Mid-array zero hole at entry {hole_idx} in noavb-rename GPT; "
                "renamed GPT must remain contiguous with zero mid-array holes."
            )
        else:
            warnings.append(
                f"Mid-array zero hole detected at entry {hole_idx}; "
                "stock Qualcomm ABL PatchGpt/UpdatePartitionAttributes can corrupt GPTs with mid-array holes."
            )
    if layout == "noavb-rename":
        if xb_a is not None and xb_a.type_guid == VBMETA_ACTIVE_TYPE_GUID:
            errors.append(
                "noavb-rename layout has xbmeta_a with VBMETA_ACTIVE_TYPE_GUID; "
                "xbmeta_a must use INACTIVE_TYPE_GUID to avoid conflicting with vbmeta_b."
            )
        if vb_b is not None:
            if active_slot == "a" and vb_b.type_guid != INACTIVE_TYPE_GUID:
                errors.append("noavb-rename layout with active slot 'a', but vbmeta_b does not have INACTIVE TypeGUID.")
            elif active_slot == "b" and vb_b.type_guid == INACTIVE_TYPE_GUID:
                errors.append("noavb-rename layout with active slot 'b', but vbmeta_b has INACTIVE TypeGUID.")
    elif layout == "legacy-hole":
        warnings.append(
            "Deprecated legacy-hole layout detected (vbmeta_a deleted). "
            "Migrate to noavb-rename (xbmeta_a / qvmfw_a / qvmfw_b) via `pabld migrate-gpt` or `fastboot oem migrate-gpt`."
        )

    if expect_layout != "any" and layout != expect_layout:
        errors.append(f"Layout mismatch: got '{layout}', expected '{expect_layout}'.")
    if expect_slot != "any" and active_slot != expect_slot:
        errors.append(f"Active slot mismatch: got '{active_slot}', expected '{expect_slot}'.")

    return {
        "ok": len(errors) == 0,
        "kind": gpt.kind,
        "sector_size": gpt.sector_size,
        "layout": layout,
        "active_slot": active_slot,
        "active_slot_source": active_src,
        "part_count": len(non_empty),
        "header_crc_ok": gpt.header_crc32 == calc_hcrc,
        "part_array_crc_ok": gpt.part_array_crc32 == calc_pcrc,
        "errors": errors,
        "warnings": warnings,
    }


def has_mid_array_zero_hole(gpt: GptImage) -> int | None:
    first_empty_idx: int | None = None
    for e in gpt.entries:
        if e.is_empty:
            if first_empty_idx is None:
                first_empty_idx = e.index
        elif first_empty_idx is not None:
            return first_empty_idx
    return None


def compact_entries(gpt: GptImage) -> None:
    non_empty = [e.copy() for e in gpt.entries if not e.is_empty]
    extra_len = max(0, gpt.part_entry_size - GPT_ENTRY_MIN_SIZE)
    compacted: list[GptEntry] = []
    for idx, entry in enumerate(non_empty):
        entry.index = idx
        compacted.append(entry)
    for idx in range(len(non_empty), gpt.num_part_entries):
        compacted.append(
            GptEntry(
                index=idx,
                type_guid=b"\x00" * 16,
                unique_guid=b"\x00" * 16,
                first_lba=0,
                last_lba=0,
                attrs=0,
                name_raw=b"\x00" * 72,
                extra=b"\x00" * extra_len,
            )
        )
    gpt.entries = compacted
    gpt.recompute_crcs()


def build_fastboot_both_bytes(gpt: GptImage) -> bytes:
    work = gpt.clone()
    compact_entries(work)
    arr_bytes = work.num_part_entries * work.part_entry_size
    part_entry_arr_sz = max(
        ((arr_bytes + work.sector_size - 1) // work.sector_size) * work.sector_size,
        16384,
    )
    pad = b"\x00" * (part_entry_arr_sz - arr_bytes)
    work.array_trailing_padding = pad
    work.raw_size = (2 * work.sector_size) + part_entry_arr_sz
    work.recompute_crcs()

    arr_sectors = part_entry_arr_sz // work.sector_size
    bak = work.clone()
    bak.kind = "backup"
    bak.pmbr_sector = b""
    bak.current_lba = work.backup_lba
    bak.backup_lba = work.current_lba
    bak.part_entry_lba = work.backup_lba - arr_sectors
    bak.array_trailing_padding = pad
    bak.raw_size = part_entry_arr_sz + work.sector_size
    bak.recompute_crcs()

    both = work.serialize() + bak.serialize()
    expected_sz = (3 * work.sector_size) + (2 * part_entry_arr_sz)
    if len(both) != expected_sz:
        raise ValueError(f"Unexpected gpt_both size {len(both)} (expected {expected_sz}).")
    return both


def parse_gpt_both_bytes(data: bytes) -> tuple[GptImage, GptImage] | None:
    for sec in (4096, 512):
        if (
            len(data) >= sec * 5
            and data[sec : sec + 8] == GPT_SIGNATURE
            and data[-sec : -sec + 8] == GPT_SIGNATURE
        ):
            num_part_entries, part_entry_size = struct.unpack_from("<II", data, sec + 80)
            if part_entry_size < GPT_ENTRY_MIN_SIZE or num_part_entries == 0:
                continue
            raw_arr = num_part_entries * part_entry_size
            part_entry_arr_sz = max(((raw_arr + sec - 1) // sec) * sec, 16384)
            if len(data) == (3 * sec) + (2 * part_entry_arr_sz):
                main_len = (2 * sec) + part_entry_arr_sz
                return parse_gpt_bytes(data[:main_len]), parse_gpt_bytes(data[main_len:])
    return None


def verify_gpt_both(
    main_gpt: GptImage,
    bak_gpt: GptImage,
    expect_layout: str = "any",
    expect_slot: str = "any",
) -> dict[str, Any]:
    ver_main = verify_gpt(main_gpt, expect_layout=expect_layout, expect_slot=expect_slot)
    ver_bak = verify_gpt(bak_gpt, expect_layout=expect_layout, expect_slot=expect_slot)
    errors = list(ver_main["errors"])
    for err in ver_bak["errors"]:
        msg = f"backup: {err}"
        if msg not in errors:
            errors.append(msg)
    if main_gpt.pack_entries() != bak_gpt.pack_entries():
        errors.append("Primary and backup partition entry arrays do not match.")
    hole_idx = has_mid_array_zero_hole(main_gpt)
    if hole_idx is not None:
        errors.append(
            f"Mid-array zero hole at entry {hole_idx} in gpt_both image; "
            "Xiaomi/Qualcomm Fastboot PatchGpt stops at the first zero entry and corrupts the preceding entry."
        )
    warnings = list(dict.fromkeys(ver_main["warnings"] + ver_bak["warnings"]))
    return {
        "ok": len(errors) == 0,
        "kind": "both",
        "sector_size": main_gpt.sector_size,
        "layout": ver_main["layout"],
        "active_slot": ver_main["active_slot"],
        "active_slot_source": ver_main["active_slot_source"],
        "part_count": ver_main["part_count"],
        "header_crc_ok": ver_main["header_crc_ok"] and ver_bak["header_crc_ok"],
        "part_array_crc_ok": ver_main["part_array_crc_ok"] and ver_bak["part_array_crc_ok"],
        "errors": errors,
        "warnings": warnings,
    }


def switch_active_slot(
    gpt: GptImage,
    target_slot: str,
    mark_inactive_unbootable: bool = False,
) -> None:
    if target_slot not in ("a", "b"):
        raise ValueError(f"Unsupported target_slot '{target_slot}' (expected 'a' or 'b').")

    current_slot, current_src = detect_active_slot(gpt)
    if current_slot not in ("a", "b"):
        raise ValueError(
            f"Cannot switch slot when current active slot is '{current_slot}'."
        )

    other_slot = "b" if target_slot == "a" else "a"

    if target_slot != current_slot:
        by_name = {e.name: e for e in gpt.entries if not e.is_empty}
        bases: list[str] = []
        seen_bases: set[str] = set()
        for name in by_name:
            if name.endswith("_a") or name.endswith("_b"):
                base = name[:-2]
                if base not in seen_bases:
                    seen_bases.add(base)
                    bases.append(base)
        for base in bases:
            ea = by_name.get(f"{base}_a")
            eb = by_name.get(f"{base}_b")
            if ea is not None and eb is not None:
                ea.type_guid, eb.type_guid = eb.type_guid, ea.type_guid

    # Special case: noavb-rename GPT has xbmeta_a + vbmeta_b without vbmeta_a.
    vb_a = gpt.find_entry("vbmeta_a")
    xb_a = gpt.find_entry("xbmeta_a")
    vb_b = gpt.find_entry("vbmeta_b")
    if vb_a is None and vb_b is not None:
        if target_slot == "b":
            vb_b.type_guid = VBMETA_ACTIVE_TYPE_GUID
        else:
            vb_b.type_guid = INACTIVE_TYPE_GUID
    if xb_a is not None:
        xb_a.type_guid = INACTIVE_TYPE_GUID

    if target_slot == current_slot and current_src == "attributes" and not mark_inactive_unbootable:
        return

    # Set Qualcomm A/B attribute bits while preserving non-A/B flags (bits 0, 60, etc.)
    active_boot_bits = (
        (3 << PART_ATT_PRIORITY_BIT)
        | PART_ATT_ACTIVE_MASK
        | (6 << PART_ATT_MAX_RETRY_CNT_BIT)
        | PART_ATT_SUCCESS_MASK
    )
    if mark_inactive_unbootable:
        inactive_boot_bits = (
            (3 << PART_ATT_PRIORITY_BIT)
            | (6 << PART_ATT_MAX_RETRY_CNT_BIT)
            | PART_ATT_SUCCESS_MASK
            | PART_ATT_UNBOOTABLE_MASK
        )
    else:
        inactive_boot_bits = (
            (2 << PART_ATT_PRIORITY_BIT)
            | (6 << PART_ATT_MAX_RETRY_CNT_BIT)
            | PART_ATT_SUCCESS_MASK
        )

    active_other_bits = (
        (3 << PART_ATT_PRIORITY_BIT)
        | PART_ATT_ACTIVE_MASK
        | (7 << PART_ATT_MAX_RETRY_CNT_BIT)
        | PART_ATT_SUCCESS_MASK
    )
    if mark_inactive_unbootable:
        inactive_other_bits = (
            (3 << PART_ATT_PRIORITY_BIT)
            | (7 << PART_ATT_MAX_RETRY_CNT_BIT)
            | PART_ATT_SUCCESS_MASK
            | PART_ATT_UNBOOTABLE_MASK
        )
    else:
        inactive_other_bits = (
            (2 << PART_ATT_PRIORITY_BIT)
            | (7 << PART_ATT_MAX_RETRY_CNT_BIT)
            | PART_ATT_SUCCESS_MASK
        )

    for e in gpt.entries:
        if e.is_empty:
            continue
        name = e.name
        if name == f"boot_{target_slot}":
            e.attrs = (e.attrs & ~PART_ATT_AB_ALL_MASK) | active_boot_bits
        elif name == f"boot_{other_slot}":
            e.attrs = (e.attrs & ~PART_ATT_AB_ALL_MASK) | inactive_boot_bits
        elif name.endswith(f"_{target_slot}"):
            e.attrs = (e.attrs & ~PART_ATT_AB_ALL_MASK) | active_other_bits
        elif name.endswith(f"_{other_slot}"):
            e.attrs = (e.attrs & ~PART_ATT_AB_ALL_MASK) | inactive_other_bits


def apply_noavb_rename(gpt: GptImage) -> list[str]:
    if gpt.find_entry("vbmeta_b") is None:
        raise SystemExit("ERROR: vbmeta_b is missing; cannot produce a valid noavb-rename LUN4 GPT.")
    vb_a = gpt.find_entry("vbmeta_a")
    xb_a = gpt.find_entry("xbmeta_a")
    if vb_a is None and xb_a is None:
        raise SystemExit(
            "ERROR: Neither vbmeta_a nor xbmeta_a exists in input GPT (looks like a legacy hole GPT). "
            "Use stock gpt_main4.bin as input, or migrate on-device with `pabld migrate-gpt` / `fastboot oem migrate-gpt`."
        )

    renamed: list[str] = []
    for src, dst in NOAVB_RENAME_PAIRS:
        src_ent = gpt.find_entry(src)
        dst_ent = gpt.find_entry(dst)
        if src_ent is not None:
            if dst_ent is not None:
                raise SystemExit(f"ERROR: Both '{src}' and '{dst}' already exist in GPT; aborting.")
            src_ent.rename(dst)
            if dst == "xbmeta_a":
                src_ent.type_guid = INACTIVE_TYPE_GUID
            renamed.append(f"{src}->{dst}")
        elif dst == "xbmeta_a" and dst_ent is not None:
            dst_ent.type_guid = INACTIVE_TYPE_GUID

    # Ensure vbmeta_b matches current active slot after renaming vbmeta_a -> xbmeta_a
    active_slot, _ = detect_active_slot(gpt)
    vb_b = gpt.find_entry("vbmeta_b")
    if vb_b is not None:
        if active_slot == "b":
            vb_b.type_guid = VBMETA_ACTIVE_TYPE_GUID
        elif active_slot == "a":
            vb_b.type_guid = INACTIVE_TYPE_GUID

    if has_mid_array_zero_hole(gpt) is not None:
        compact_entries(gpt)
    return renamed


def apply_noavb_restore(gpt: GptImage) -> list[str]:
    restored: list[str] = []
    for src, dst in NOAVB_RESTORE_PAIRS:
        src_ent = gpt.find_entry(src)
        dst_ent = gpt.find_entry(dst)
        if src_ent is not None:
            if dst_ent is not None:
                raise SystemExit(f"ERROR: Both '{src}' and '{dst}' exist in GPT; aborting restore.")
            src_ent.rename(dst)
            restored.append(f"{src}->{dst}")

    active_slot, _ = detect_active_slot(gpt)
    vb_a = gpt.find_entry("vbmeta_a")
    vb_b = gpt.find_entry("vbmeta_b")
    if vb_a is not None and vb_b is not None:
        if active_slot == "a":
            vb_a.type_guid = VBMETA_ACTIVE_TYPE_GUID
            vb_b.type_guid = INACTIVE_TYPE_GUID
        elif active_slot == "b":
            vb_a.type_guid = INACTIVE_TYPE_GUID
            vb_b.type_guid = VBMETA_ACTIVE_TYPE_GUID
    return restored


def inspect_dict(gpt: GptImage, raw_bytes: bytes, show_all: bool = False) -> dict[str, Any]:
    ver = verify_gpt(gpt)
    key_names = {
        "uefi_a", "uefi_b", "abl_a", "abl_b", "boot_a", "boot_b",
        "init_boot_a", "init_boot_b", "vendor_boot_a", "vendor_boot_b",
        "vbmeta_a", "xbmeta_a", "vbmeta_b", "pvmfw_a", "pvmfw_b",
        "qvmfw_a", "qvmfw_b", "recovery_a", "recovery_b",
    }
    entries_out = []
    for e in gpt.entries:
        if e.is_empty:
            continue
        if show_all or e.name in key_names:
            entries_out.append(
                {
                    "index": e.index,
                    "name": e.name,
                    "first_lba": e.first_lba,
                    "last_lba": e.last_lba,
                    "sectors": e.sectors,
                    "size_kib": (e.sectors * gpt.sector_size) // 1024,
                    "type_guid": format_guid_le(e.type_guid),
                    "type_guid_inactive": e.type_guid == INACTIVE_TYPE_GUID,
                    "unique_guid": format_guid_le(e.unique_guid),
                    "attrs": decode_ab_attrs(e.attrs),
                }
            )
    return {
        "sha256": sha256_bytes(raw_bytes),
        "raw_size": gpt.raw_size,
        "kind": gpt.kind,
        "sector_size": gpt.sector_size,
        "disk_guid": format_guid_le(gpt.disk_guid),
        "current_lba": gpt.current_lba,
        "backup_lba": gpt.backup_lba,
        "first_usable_lba": gpt.first_usable_lba,
        "last_usable_lba": gpt.last_usable_lba,
        "part_entry_lba": gpt.part_entry_lba,
        "num_part_entries": gpt.num_part_entries,
        "part_entry_size": gpt.part_entry_size,
        "header_crc32": f"0x{gpt.header_crc32:08x}",
        "part_array_crc32": f"0x{gpt.part_array_crc32:08x}",
        "verification": ver,
        "entries": entries_out,
    }


def cmd_inspect(args: argparse.Namespace) -> int:
    path = Path(args.file)
    raw = path.read_bytes()
    both_pair = parse_gpt_both_bytes(raw)
    if both_pair is not None:
        main_gpt, bak_gpt = both_pair
        info = inspect_dict(main_gpt, raw, show_all=args.all)
        info["kind"] = "both"
        info["raw_size"] = len(raw)
        info["verification"] = verify_gpt_both(main_gpt, bak_gpt)
    else:
        gpt = parse_gpt_bytes(raw)
        info = inspect_dict(gpt, raw, show_all=args.all)
    if args.json:
        print(json.dumps(info, indent=2))
        return 0

    ver = info["verification"]
    print(f"File: {path} ({info['raw_size']} bytes, sha256={info['sha256'][:16]}...)")
    print(
        f"Type: GPT {info['kind']} | sector={info['sector_size']}B | "
        f"layout={ver['layout']} | active_slot={ver['active_slot']} ({ver['active_slot_source']})"
    )
    print(
        f"Disk GUID: {info['disk_guid']} | parts={ver['part_count']}/{info['num_part_entries']} "
        f"(entry_sz={info['part_entry_size']})"
    )
    print(
        f"LBAs: current={info['current_lba']} backup={info['backup_lba']} "
        f"usable=[{info['first_usable_lba']}..{info['last_usable_lba']}]"
    )
    print(
        f"CRCs: header={info['header_crc32']} (ok={ver['header_crc_ok']}) | "
        f"array={info['part_array_crc32']} (ok={ver['part_array_crc_ok']})"
    )
    if ver["warnings"]:
        for w in ver["warnings"]:
            print(f"WARN: {w}")
    if ver["errors"]:
        for err in ver["errors"]:
            print(f"ERROR: {err}")

    label = "All partitions" if args.all else "Key A/B & AVB partitions"
    print(f"\n{label}:")
    print(f"  {'Idx':>3s}  {'Name':<16s}  {'LBA Range':<19s}  {'Size':>8s}  {'Attrs':<18s}  {'Flags'}")
    for e in info["entries"]:
        a = e["attrs"]
        flags = (
            f"prio={a['priority']} act={int(a['active'])} "
            f"ret={a['retry_count']} ok={int(a['successful'])} "
            f"unboot={int(a['unbootable'])}"
        )
        if e["type_guid_inactive"]:
            flags += " [INACTIVE_GUID]"
        lba_str = f"{e['first_lba']}..{e['last_lba']}"
        print(
            f"  {e['index']:3d}  {e['name']:<16s}  {lba_str:<19s}  {e['size_kib']:>6d}K  "
            f"{a['raw_hex']:<18s}  {flags}"
        )
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    path = Path(args.file)
    raw = path.read_bytes()
    both_pair = parse_gpt_both_bytes(raw)
    if both_pair is not None:
        main_gpt, bak_gpt = both_pair
        ver = verify_gpt_both(main_gpt, bak_gpt, expect_layout=args.expect_layout, expect_slot=args.expect_slot)
    else:
        gpt = parse_gpt_bytes(raw)
        ver = verify_gpt(gpt, expect_layout=args.expect_layout, expect_slot=args.expect_slot)
    if args.json:
        print(json.dumps(ver, indent=2))
    else:
        status = "PASS" if ver["ok"] else "FAIL"
        print(
            f"[{status}] {path}: kind={ver['kind']} layout={ver['layout']} "
            f"active_slot={ver['active_slot']} parts={ver['part_count']} "
            f"hcrc={ver['header_crc_ok']} pcrc={ver['part_array_crc_ok']}"
        )
        for w in ver["warnings"]:
            print(f"  WARN: {w}")
        for err in ver["errors"]:
            print(f"  ERROR: {err}")
    return 0 if ver["ok"] else 1


def cmd_diff(args: argparse.Namespace) -> int:
    ga = parse_gpt_bytes(Path(args.file_a).read_bytes())
    gb = parse_gpt_bytes(Path(args.file_b).read_bytes())
    print(f"Comparing {args.file_a} vs {args.file_b}:")
    for field in (
        "kind", "sector_size", "current_lba", "backup_lba",
        "first_usable_lba", "last_usable_lba", "num_part_entries", "part_entry_size",
    ):
        va, vb = getattr(ga, field), getattr(gb, field)
        if va != vb:
            print(f"  HEADER {field}: {va} -> {vb}")
    if ga.disk_guid != gb.disk_guid:
        print(f"  HEADER disk_guid: {format_guid_le(ga.disk_guid)} -> {format_guid_le(gb.disk_guid)}")
    if ga.header_crc32 != gb.header_crc32:
        print(f"  HEADER header_crc32: 0x{ga.header_crc32:08x} -> 0x{gb.header_crc32:08x}")
    if ga.part_array_crc32 != gb.part_array_crc32:
        print(f"  HEADER part_array_crc32: 0x{ga.part_array_crc32:08x} -> 0x{gb.part_array_crc32:08x}")

    ma = {e.index: e for e in ga.entries if not e.is_empty}
    mb = {e.index: e for e in gb.entries if not e.is_empty}
    changes = 0
    for idx in sorted(set(ma) | set(mb)):
        ea, eb = ma.get(idx), mb.get(idx)
        if ea is None and eb is not None:
            print(f"  + [{idx:2d}] {eb.name} ({eb.first_lba}..{eb.last_lba})")
            changes += 1
        elif eb is None and ea is not None:
            print(f"  - [{idx:2d}] {ea.name} ({ea.first_lba}..{ea.last_lba})")
            changes += 1
        elif ea is not None and eb is not None:
            diffs = []
            if ea.name != eb.name:
                diffs.append(f"name {ea.name}->{eb.name}")
            if (ea.first_lba, ea.last_lba) != (eb.first_lba, eb.last_lba):
                diffs.append(f"LBA {ea.first_lba}..{ea.last_lba}->{eb.first_lba}..{eb.last_lba}")
            if ea.type_guid != eb.type_guid:
                diffs.append(f"type {format_guid_le(ea.type_guid)}->{format_guid_le(eb.type_guid)}")
            if ea.unique_guid != eb.unique_guid:
                diffs.append("unique_guid changed")
            if ea.attrs != eb.attrs:
                diffs.append(f"attrs 0x{ea.attrs:016x}->0x{eb.attrs:016x}")
            if diffs:
                print(f"  ~ [{idx:2d}] {ea.name}: {', '.join(diffs)}")
                changes += 1
    if changes == 0:
        print("  No partition entry differences.")
    return 0


def _write_checked(path: Path, data: bytes, force: bool, input_path: Path) -> None:
    if path.resolve() == input_path.resolve() and not force:
        raise SystemExit(f"ERROR: Refusing to overwrite input file {path} without --force.")
    if path.exists() and not force:
        raise SystemExit(f"ERROR: Output file already exists: {path} (pass --force to overwrite).")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _derive_backup_path(main_out: Path) -> Path:
    name = main_out.name
    if "main" in name:
        return main_out.with_name(name.replace("main", "backup", 1))
    return main_out.with_name(f"{main_out.stem}_backup{main_out.suffix}")


def _derive_fastboot_both_path(main_out: Path, slot_opt: str, out_dir: Path, input_path: Path) -> Path:
    if slot_opt == "keep":
        return out_dir / f"{input_path.stem}.fastboot_both.bin"
    return out_dir / f"Fastboot_GPT_both4_{slot_opt.upper()}.bin"


def _write_edl_gpt_xmls(
    out_dir: Path,
    slot_tag: str,
    main_name: str,
    bak_name: str,
    sector_size: int,
    phys_lun: int,
    main_sectors: int,
    bak_sectors: int,
    patch_xml_path: Path | None,
    force: bool,
    input_path: Path,
    emit_patch_disk: bool = True,
) -> tuple[Path, Path | None]:
    main_kb = (main_sectors * sector_size) / 1024.0
    bak_bytes = bak_sectors * sector_size
    bak_kb = bak_bytes / 1024.0
    raw_xml = (
        '<?xml version="1.0" ?>\n'
        "<data>\n"
        "  <!--NOTE: Generated by gpt_tool.py for EDL GPT-only flashing (no other partitions touched)-->\n"
        f"  <!--NOTE: Sector size is {sector_size}bytes-->\n"
        f'  <program SECTOR_SIZE_IN_BYTES="{sector_size}" file_sector_offset="0" filename="{main_name}" '
        f'label="PrimaryGPT" num_partition_sectors="{main_sectors}" partofsingleimage="true" '
        f'physical_partition_number="{phys_lun}" readbackverify="false" size_in_KB="{main_kb:.1f}" '
        f'sparse="false" start_byte_hex="0x0" start_sector="0"/>\n'
        f'  <program SECTOR_SIZE_IN_BYTES="{sector_size}" file_sector_offset="0" filename="{bak_name}" '
        f'label="BackupGPT" num_partition_sectors="{bak_sectors}" partofsingleimage="true" '
        f'physical_partition_number="{phys_lun}" readbackverify="false" size_in_KB="{bak_kb:.1f}" '
        f'sparse="false" start_byte_hex="({sector_size}*NUM_DISK_SECTORS)-{bak_bytes}." '
        f'start_sector="NUM_DISK_SECTORS-{bak_sectors}."/>\n'
        "</data>\n"
    )
    raw_path = out_dir / f"rawprogram{phys_lun}_gpt_{slot_tag}.xml"
    _write_checked(raw_path, raw_xml.encode("utf-8"), force=force, input_path=input_path)

    patch_out: Path | None = None
    if emit_patch_disk and patch_xml_path is not None:
        tree = ET.parse(patch_xml_path)
        root = tree.getroot()
        disk_patches = [e for e in root.findall(".//patch") if e.attrib.get("filename") == "DISK"]
        if disk_patches:
            lines = [
                '<?xml version="1.0" ?>',
                "<patches>",
                "  <!--NOTE: Generated by gpt_tool.py; contains only filename=\"DISK\" patches for EDL-->",
            ]
            for elem in disk_patches:
                attrs = " ".join(f'{k}="{v}"' for k, v in elem.attrib.items())
                lines.append(f"  <patch {attrs}/>")
            lines.append("</patches>\n")
            patch_out = out_dir / f"patch{phys_lun}_disk.xml"
            _write_checked(patch_out, "\n".join(lines).encode("utf-8"), force=force, input_path=input_path)
    return raw_path, patch_out


def cmd_patch(args: argparse.Namespace) -> int:
    input_path = Path(args.input)
    raw = input_path.read_bytes()
    base_gpt = parse_gpt_bytes(raw)

    if args.mode in ("noavb-rename", "restore") and base_gpt.kind != "main":
        raise SystemExit(f"ERROR: --mode {args.mode} requires a gpt_main image input (pass --with-backup to emit gpt_backup).")

    arr_sectors = _compute_arr_sectors(base_gpt)
    patch_xml_info: PatchXmlInfo | None = None
    if args.patch_xml:
        try:
            patch_xml_info = parse_patch_xml(Path(args.patch_xml), arr_sectors=arr_sectors)
            validate_patch_xml_against_gpt(patch_xml_info, base_gpt)
        except ValueError as exc:
            raise SystemExit(f"ERROR: {exc}") from exc

    if args.disk_sectors is not None:
        if patch_xml_info is not None and patch_xml_info.disk_sectors is not None and patch_xml_info.disk_sectors != args.disk_sectors:
            raise SystemExit(
                f"ERROR: --disk-sectors {args.disk_sectors} conflicts with {args.patch_xml} "
                f"({patch_xml_info.disk_sectors} from {patch_xml_info.disk_sectors_source})."
            )
        effective_disk_sectors: int | None = args.disk_sectors
    elif patch_xml_info is not None and patch_xml_info.disk_sectors is not None:
        effective_disk_sectors = patch_xml_info.disk_sectors
        print(
            f"INFO: Detected disk_sectors={effective_disk_sectors} from {args.patch_xml} "
            f"({patch_xml_info.disk_sectors_source})."
        )
    else:
        effective_disk_sectors = None
        if patch_xml_info is not None:
            print(
                f"INFO: {args.patch_xml} ({patch_xml_info.xml_kind}) uses symbolic NUM_DISK_SECTORS placeholders; "
                "validated offsets/CRC rules against GPT."
            )
            print(
                "INFO: Firehose resolves LUN sector count on-device when flashing with patch*.xml; "
                "pass --disk-sectors <N> (or a readback rawprogram*.xml) to bake LUN size offline."
            )

    if effective_disk_sectors is not None:
        if effective_disk_sectors <= base_gpt.first_usable_lba + 16:
            raise SystemExit(f"ERROR: disk_sectors {effective_disk_sectors} is too small.")
        old_last_usable = base_gpt.last_usable_lba
        backup_header_delta = (patch_xml_info.backup_header_delta if patch_xml_info and patch_xml_info.backup_header_delta else 1)
        last_usable_delta = (
            patch_xml_info.last_usable_delta
            if patch_xml_info and patch_xml_info.last_usable_delta
            else (arr_sectors + 2)
        )
        last_parti_delta = (
            patch_xml_info.last_parti_delta
            if patch_xml_info and patch_xml_info.last_parti_delta
            else last_usable_delta
        )
        base_gpt.backup_lba = effective_disk_sectors - backup_header_delta
        base_gpt.last_usable_lba = effective_disk_sectors - last_usable_delta
        lp = base_gpt.find_entry("last_parti")
        if lp is not None and (lp.first_lba > lp.last_lba or lp.last_lba == old_last_usable):
            lp.last_lba = effective_disk_sectors - last_parti_delta

    if args.both and args.slot is not None and args.slot != "both":
        raise SystemExit(f"ERROR: --both cannot be combined with --slot {args.slot}.")
    effective_slot = "both" if args.both else (args.slot or "keep")

    slots_to_emit: list[str]
    if effective_slot == "keep":
        slots_to_emit = ["keep"]
    elif effective_slot in ("a", "b"):
        slots_to_emit = [effective_slot]
    else:
        slots_to_emit = ["a", "b"]

    if len(slots_to_emit) > 1 and args.output:
        raise SystemExit("ERROR: -o/--output cannot be used with --both / --slot both; use --out-dir instead.")

    out_dir = Path(args.out_dir) if args.out_dir else input_path.parent
    generated: list[Path] = []
    switched_any = False
    has_unexpanded_lp = any(is_unexpanded_last_parti(e, base_gpt) for e in base_gpt.entries if not e.is_empty)
    auto_edl_symbolic = bool(
        has_unexpanded_lp
        and patch_xml_info is not None
        and patch_xml_info.xml_kind == "patch"
        and effective_disk_sectors is None
    )
    emit_backup = bool(args.with_backup or auto_edl_symbolic)
    emitted_patch_disk = False

    for slot_opt in slots_to_emit:
        work = base_gpt.clone()

        if slot_opt in ("a", "b"):
            cur_slot, _ = detect_active_slot(work)
            if cur_slot != slot_opt:
                switched_any = True
            switch_active_slot(
                work,
                slot_opt,
                mark_inactive_unbootable=args.mark_inactive_unbootable,
            )

        if args.mode == "noavb-rename":
            changed = apply_noavb_rename(work)
            expect_layout = "noavb-rename"
        elif args.mode == "restore":
            changed = apply_noavb_restore(work)
            expect_layout = "stock"
        else:
            changed = []
            expect_layout = "any"

        work.recompute_crcs()
        out_bytes = work.serialize()
        check_gpt = parse_gpt_bytes(out_bytes)
        expect_slot = slot_opt if slot_opt in ("a", "b") else "any"
        ver = verify_gpt(check_gpt, expect_layout=expect_layout, expect_slot=expect_slot)
        if not ver["ok"]:
            raise SystemExit(f"ERROR: Post-patch verification failed: {ver['errors']}")

        if args.output:
            out_path = Path(args.output)
        elif slot_opt == "keep":
            if args.mode == "noavb-rename":
                suffix = ".noavb_rename.bin"
            elif args.mode == "restore":
                suffix = ".stock_restored.bin"
            else:
                suffix = ".fixed.bin"
            out_path = out_dir / f"{input_path.stem}{suffix}"
        else:
            tag = slot_opt.upper()
            if args.mode == "noavb-rename":
                out_path = out_dir / f"NoAvb_GPT_main4_{tag}.bin"
            elif args.mode == "restore":
                out_path = out_dir / f"Stock_GPT_main4_{tag}.bin"
            else:
                out_path = out_dir / f"{input_path.stem}_{tag}{input_path.suffix}"

        _write_checked(out_path, out_bytes, force=args.force, input_path=input_path)
        generated.append(out_path)
        print(
            f"Wrote {out_path} (layout={ver['layout']}, active_slot={ver['active_slot']}, "
            f"renamed={changed or 'none'}, sha256={sha256_bytes(out_bytes)[:16]}...)"
        )
        for w in ver["warnings"]:
            print(f"  WARN: {w}")

        bak_path: Path | None = None
        bak_sectors = 0
        if emit_backup:
            bak_gpt = check_gpt.build_backup_image()
            bak_bytes = bak_gpt.serialize()
            bak_ver = verify_gpt(parse_gpt_bytes(bak_bytes), expect_layout=expect_layout, expect_slot=expect_slot)
            if not bak_ver["ok"]:
                raise SystemExit(f"ERROR: Backup GPT verification failed: {bak_ver['errors']}")
            bak_path = _derive_backup_path(out_path)
            _write_checked(bak_path, bak_bytes, force=args.force, input_path=input_path)
            generated.append(bak_path)
            bak_sectors = len(bak_bytes) // bak_gpt.sector_size
            print(
                f"Wrote {bak_path} (kind=backup, current_lba={bak_gpt.current_lba}, "
                f"part_entry_lba={bak_gpt.part_entry_lba}, sha256={sha256_bytes(bak_bytes)[:16]}...)"
            )

        if auto_edl_symbolic and bak_path is not None and patch_xml_info is not None:
            phys_lun = patch_xml_info.physical_partition_number if patch_xml_info.physical_partition_number is not None else 4
            main_sectors = len(out_bytes) // check_gpt.sector_size
            slot_tag = slot_opt.upper() if slot_opt in ("a", "b") else "KEEP"
            raw_xml_path, patch_disk_path = _write_edl_gpt_xmls(
                out_dir=out_dir,
                slot_tag=slot_tag,
                main_name=out_path.name,
                bak_name=bak_path.name,
                sector_size=check_gpt.sector_size,
                phys_lun=phys_lun,
                main_sectors=main_sectors,
                bak_sectors=bak_sectors,
                patch_xml_path=patch_xml_info.path,
                force=args.force,
                input_path=input_path,
                emit_patch_disk=not emitted_patch_disk,
            )
            generated.append(raw_xml_path)
            print(f"Wrote {raw_xml_path} (EDL GPT-only rawprogram XML)")
            if patch_disk_path is not None:
                emitted_patch_disk = True
                generated.append(patch_disk_path)
                print(f"Wrote {patch_disk_path} (EDL DISK-only patch XML)")

        if args.fastboot_both:
            fb_bytes = build_fastboot_both_bytes(check_gpt)
            fb_pair = parse_gpt_both_bytes(fb_bytes)
            if fb_pair is None:
                raise SystemExit("ERROR: Failed to parse generated gpt_both image.")
            fb_ver = verify_gpt_both(
                fb_pair[0], fb_pair[1], expect_layout=expect_layout, expect_slot=expect_slot
            )
            if not fb_ver["ok"]:
                raise SystemExit(f"ERROR: Fastboot gpt_both verification failed: {fb_ver['errors']}")
            fb_path = _derive_fastboot_both_path(out_path, slot_opt, out_dir, input_path)
            _write_checked(fb_path, fb_bytes, force=args.force, input_path=input_path)
            generated.append(fb_path)
            print(
                f"Wrote {fb_path} (kind=fastboot-both, size={len(fb_bytes)}B, compacted=True, "
                f"layout={fb_ver['layout']}, active_slot={fb_ver['active_slot']}, sha256={sha256_bytes(fb_bytes)[:16]}...)"
            )

    if has_unexpanded_lp:
        print(
            "WARNING: Output gpt_main*/gpt_backup* files still have an unexpanded 'last_parti'. "
            "NEVER flash unexpanded gpt_main* standalone in 9008 without matching gpt_backup* AND patch4_disk.xml! "
            "For stock fastboot, use --fastboot-both (`fastboot flash partition:4 Fastboot_GPT_both4_<SLOT>.bin`)."
        )
    if args.fastboot_both:
        print(
            "NOTE: Fastboot gpt_both4 images are compacted (no mid-array zero holes) for stock Xiaomi/Qualcomm "
            "`fastboot flash partition:4 <file>`, which auto-expands last_parti to device capacity without erasing LUN data."
        )
    if switched_any or effective_slot in ("a", "b", "both"):
        print(
            "NOTE: On UFS devices, switching active slot via LUN4 GPT must match UFS Boot LUN "
            "(Slot A -> LUN 1 / xbl_a, Slot B -> LUN 2 / xbl_b) if changing boot slot in EDL."
        )
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Inspect, verify, diff, repair, and patch Qualcomm LUN4 GPT images."
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_ins = sub.add_parser("inspect", help="Inspect GPT header, CRCs, and partitions")
    p_ins.add_argument("file", help="Path to gpt_main*.bin or gpt_backup*.bin")
    p_ins.add_argument("--all", action="store_true", help="List all non-empty partitions")
    p_ins.add_argument("--json", action="store_true", help="Emit JSON output")
    p_ins.set_defaults(func=cmd_inspect)

    p_ver = sub.add_parser("verify", help="Verify GPT signatures, CRCs, LBA bounds, and A/B consistency")
    p_ver.add_argument("file", help="Path to gpt_main*.bin or gpt_backup*.bin")
    p_ver.add_argument(
        "--expect-layout",
        choices=("any", "stock", "noavb-rename", "legacy-hole", "other"),
        default="any",
    )
    p_ver.add_argument("--expect-slot", choices=("any", "a", "b"), default="any")
    p_ver.add_argument("--json", action="store_true", help="Emit JSON output")
    p_ver.set_defaults(func=cmd_verify)

    p_diff = sub.add_parser("diff", help="Compare two GPT images")
    p_diff.add_argument("file_a", help="First GPT image")
    p_diff.add_argument("file_b", help="Second GPT image")
    p_diff.set_defaults(func=cmd_diff)

    p_pat = sub.add_parser("patch", help="Patch or repair a GPT image and recompute CRC32")
    p_pat.add_argument("input", help="Input stock or existing GPT image")
    p_pat.add_argument(
        "--mode",
        choices=("noavb-rename", "restore", "fix-crc"),
        default="noavb-rename",
        help="Patch mode (default: noavb-rename: vbmeta_a->xbmeta_a, pvmfw_a/b->qvmfw_a/b)",
    )
    p_pat.add_argument(
        "--slot",
        choices=("keep", "a", "b", "both"),
        default=None,
        help="Target active slot (default: keep existing; --both is shorthand for --slot both)",
    )
    p_pat.add_argument(
        "--both",
        action="store_true",
        help="Shorthand for --slot both: emit both Slot A and Slot B patched GPT images",
    )
    p_pat.add_argument("-o", "--output", default="", help="Output file path (single-slot modes only)")
    p_pat.add_argument("--out-dir", default="", help="Output directory (default: input parent)")
    p_pat.add_argument(
        "--with-backup",
        action="store_true",
        help="Also emit matching gpt_backup*.bin",
    )
    p_pat.add_argument(
        "--fastboot-both",
        action="store_true",
        help="Emit 45056-byte compacted gpt_both image(s) (Fastboot_GPT_both4_<SLOT>.bin) directly accepted by Xiaomi/Qualcomm stock fastboot flash partition:4",
    )
    p_pat.add_argument(
        "--mark-inactive-unbootable",
        action="store_true",
        help="Set UNBOOTABLE bit on inactive slot entries when switching slots",
    )
    p_pat.add_argument(
        "--disk-sectors",
        type=int,
        default=None,
        help="Optional total LUN sector count to update backup_lba and last_usable_lba",
    )
    p_pat.add_argument(
        "--patch-xml",
        default="",
        help="Optional Qualcomm patch*.xml (or readback rawprogram*.xml) to validate GPT offsets and auto-detect LUN sector count when numeric values are present",
    )
    p_pat.add_argument("--force", action="store_true", help="Allow overwriting existing files")
    p_pat.set_defaults(func=cmd_patch)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    sys.exit(main())
