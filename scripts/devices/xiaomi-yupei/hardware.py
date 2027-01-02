#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Validate the Pad 8 .12 extraction cache and NOSB image against its reviewed plan."""
import argparse
import json
import sys
from hashlib import sha256
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import device_config
import extract_dxe as ex

SPEC = "sm8735/xiaomi-yupei"
CACHE = ex.ROOT / "extracted" / SPEC
SHIM_SHA = "054e114d431d52ff06f38084339a4709b0692bfc6846f0d58c2f4b40ed3b8945"
STOCK_FILES_SHA = "fd9a4ac198b58398258f2a2ee8f7b7f548f7cc370143993e69cd8b2bf5df7980"
APRIORI = "fc510ee7-ffdc-11d4-bd41-0080c73c8881"
APRIORI_SHA = "a45c2c7daa027b6e25083b12d56103f0b12e169aaec4cbe62b11162a772ff896"
CHARGER = "QcomChargerDxeLA"
STOCK_CHARGER_SHA = "402d3e4d77c95f7f667aa4ec6225f4b939653663942058e0e17e2f47973279aa"
VERSION = "OS4.0.12.0.XPZCNXM"
UEFI_SHA = "e3af3b8c7897c666796d86927da6fe3dd5c15411b7d332ffdb2d67ca68de85f8"
SOURCES = {
    "ButtonsDxe": "15d7956e08a8d1d9e5c6a0e2fa9a50ff8e2fd18e09b4d3da6cdf0c91a51f2dc6",
    "ClockDxe": "00a4bd0c2875340e9bc25a98d75d2fead3cfdc90c48585895c25a2bca6efde11",
    "QcomWDogDxe": "65c6068e23c99a515e23e5c3222345d53327911091af106f6f9de1a3e6ae900c",
    "UFSDxe": "31d6864464f2b8c429a4f1f6dedd7ee3b440e4030a6c3977cd80600fe4207d51",
    "UsbConfigDxe": "8f70686b0fafd486103059b255af2801f9ba701a3c1ea26a68ecccf6fc38e246",
    "SPMIDxe": "83252a2abc31226e8872e4fca9cef807466313aa68e3c8674d5f623b75d383de",
    "PmicDxe": "b52d4903f4c8cbfdb0bc66aad1b8ba7a2f0b412007005c878726c4191f53d399",
    "EXFG": "2876467e5e5cd5d65c9653f933f355fefc474e061252c395706c294cd12ca643",
}
# Locks the exact resolved machine-code bytes and output digests of all 25 ASM sites.
PLAN_SHA = "1236a4ca2b9a9dde164c4ba563e27e67e7dfb1904e2dadc3365e66de3c9dee72"
sha = ex.sha256_bytes


def require(ok, why):
    if not ok:
        raise ValueError(f"yupei: {why}")


def digest(data):
    return sha256(data).hexdigest()


def plan_digest(plan):
    return digest(json.dumps(plan, sort_keys=True, separators=(",", ":")).encode())


def profile(cfg):
    fw, vf = cfg["firmware_extract"], cfg["verify"]
    require((cfg["soc"], cfg["device"]) == tuple(SPEC.split("/"))
            and fw["baseline_version"] == VERSION and fw["uefi_elf_sha256"] == UEFI_SHA,
            "wrong factory profile")
    require(not cfg.get("analysis_only") and cfg["experimental"] is True
            and cfg["release"]["generate_update_json"] is False
            and cfg["oem_profile"]["supports_no_avb"] is True
            and vf.get("check_bds_linuxloader_only") is True, "expected experimental NOSB profile")
    require(fw.get("source_dxe_sha256") == SOURCES, "unexpected .12 source digests")
    resolved = ex.resolve_all_device_patches(cfg)
    require(
        sum(len(plist) for plist in resolved.values()) == 25
        and all(rp.orig_bytes is not None for plist in resolved.values() for rp in plist),
        "incomplete .12 ASM patch metadata",
    )
    canonical_patches = {
        drv: [[rp.offset_raw, rp.patch_bytes.hex()] for rp in plist]
        for drv, plist in resolved.items()
    }
    plan = {"dxe_binary_patches": canonical_patches, "patched_dxe_sha256": fw["patched_dxe_sha256"]}
    require(set(plan["dxe_binary_patches"]) == set(plan["patched_dxe_sha256"]) == set(SOURCES)
            and plan_digest(plan) == PLAN_SHA, "unreviewed Post-ABL profile")
    return plan


def stock_manifest():
    cfg = device_config.load_device_spec(SPEC)
    plan = profile(cfg)
    manifest = ex.load_device_overlay_manifest(cfg, ex.load_qcom_guid_catalog())
    stamp = json.loads((CACHE / ex.STAMP_FILENAME).read_bytes())
    require(stamp["device_spec"] == SPEC and stamp["baseline_version"] == VERSION
            and stamp["uefi_elf_sha256"] == UEFI_SHA and stamp["patched_dxe_count"] == 8,
            "wrong .12 extraction record")
    files = stamp["files"]
    # Replacing eight input hashes recovers the original 63-driver manifest.
    original = files.copy()
    for name, _, inf in manifest["dxe_specs"]:
        if name in SOURCES:
            rel = (Path("Binaries") / inf).with_suffix(".efi").as_posix()
            require(files[rel] == plan["patched_dxe_sha256"][name], f"{name} digest drift")
            original[rel] = SOURCES[name]
    require(sha(json.dumps(original, sort_keys=True).encode()) == STOCK_FILES_SHA,
            "non-driver changes outside the reviewed set")
    require(ex.is_cache_valid(CACHE, cfg, manifest), "candidate cache missing or altered")
    return manifest


def section(files, guid, kind, optional=False):
    found = [f for f in files if f["guid"] == guid]
    require(len(found) == 1, f"missing or duplicate GUID {guid}")
    matches = [s["data"] for s in found[0]["sections"] if s["type"] == kind]
    if optional and not matches:
        return None
    require(len(matches) == 1, f"expected one section {kind} in {guid}")
    return matches[0]


def check_tree(tree):
    """Check the files copied by the build, before compilation."""
    stock_manifest()
    files = json.loads((CACHE / ex.STAMP_FILENAME).read_bytes())["files"]
    for rel, digest_value in files.items():
        path = tree / rel
        require(path.is_file() and not path.is_symlink() and sha(path.read_bytes()) == digest_value,
                f"unreviewed staged file {rel}")
    for suffix in (".efi", ".depex"):
        actual = {p.relative_to(tree).as_posix() for p in (tree / "Binaries").rglob("*" + suffix)}
        require(actual == {p for p in files if p.endswith(suffix)}, f"unexpected staged {suffix} set")


def audit(outer, inner):
    cfg = device_config.load_device_spec(SPEC)
    plan = profile(cfg)
    manifest = stock_manifest()
    files = inner["files"]
    apr = section(files, APRIORI, 0x19)
    require(len(apr) == 85 * 16 and sha(apr) == APRIORI_SHA, "NOSB APRIORI changed")
    guids = {entry[1] for entry in manifest["dxe_specs"]}
    require(len(guids) == len(manifest["dxe_specs"]) == 63, "driver list changed")
    deps = 0
    rows = {}
    for name, guid, inf in manifest["dxe_specs"]:
        require(not any(f["guid"] == guid for f in outer["files"]), f"{name} duplicate outer driver")
        path = Path("Binaries") / inf
        pe = section(files, guid, 0x10)
        require(section(files, guid, 0x12, optional=True) is None, f"{name} unexpected TE")
        depex = section(files, guid, 0x13, optional=True)
        dep = (CACHE / path).with_suffix(".depex")
        require(depex == (dep.read_bytes() if dep.is_file() else None), f"{name} DEPEX")
        deps += int(depex is not None)
        rel = path.with_suffix(".efi")
        expected = (CACHE / rel).read_bytes()
        expected_sha = sha(expected)
        if name == CHARGER:
            require(expected_sha == STOCK_CHARGER_SHA, "stock charger mismatch")
        require(pe == expected, f"{name} unexpected PE")
        rows[name] = {"guid": guid, "original_sha256": SOURCES.get(name, expected_sha),
                      "sha256": expected_sha, "post_abl_sites": len(plan["dxe_binary_patches"].get(name, []))}
    require(len(rows) == 63 and deps == 53, "unexpected NOSB driver or dependency count")
    count = 0
    for guid, name, rel, location in manifest["freeform_specs"]:
        area = files if location == "inner" else files + outer["files"]
        blob = section(area, guid, 0x19)
        require(blob == (CACHE / "Binaries" / "RawFiles" / rel).read_bytes(), f"{name} RAW")
        count += 1
    require(count == 73, "resource count")
    changed = {n for n, info in rows.items() if info["sha256"] != info["original_sha256"]}
    require(changed == set(SOURCES), "modified driver set mismatch")
    return {"stock_driver_count": len(rows) - len(changed), "modified_driver_count": len(changed),
            "total_driver_count": len(rows), "post_abl_sites": sum(r["post_abl_sites"] for r in rows.values()),
            "charger_unchanged": True, "post_abl_plan_sha256": PLAN_SHA,
            "apriori_entries": len(apr) // 16, "depex_count": deps,
            "raw_resources": count, "drivers": rows, "hardware_validated": False}


def verify_image(boot, outer, inner):
    require(sha(boot["payload"][:112]) == SHIM_SHA, "BootShim mismatch")
    require(boot["total_size"] <= 0x7FF000 and boot["ramdisk_size"] == 0,
            "invalid front image layout")
    require(boot["os_version_raw"] == "0x220001a9", "unexpected boot header OS version")
    require(b"UFS HCI Status" not in boot["payload"][112:], "unexpected static UFS controller map")
    return audit(outer, inner)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-tree", type=Path, required=True)
    check_tree(parser.parse_args().check_tree)
    print("Pad 8 NOSB: verified .12 inputs and eight reviewed driver recipes before compilation.")
