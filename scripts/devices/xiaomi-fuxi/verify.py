# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Offline checks for the locked xiaomi-fuxi Post-ABL profile."""

import hashlib


def verify(cfg, boot, outer, inner, ll_pe, extract_profile):
    expected_patches = {
        "ClockDxe": [["0x0C52C", "1f2003d5"]],
        "SPMIDxe": [["0x01554", "00008052c0035fd6"], ["0x02EAC", "00008052c0035fd6"]],
        "PmicDxe": [["0x14744", "00008052c0035fd6"], ["0x1CAF4", "00008052c0035fd6"]],
        "UFSDxe": [["0x09574", "210080d225050094"], ["0x09E30", "00008052c0035fd6"]],
        "UsbConfigDxe": [["0x03F70", "96000014"], ["0x0538C", "0e000014"]],
        "QcomChargerDxeLA": [
            ["0x07F04", "48008052080000b9e0031faac0035fd6"],
            ["0x0D980", "600000b4096a9852090000b9e0031faac0035fd6"],
            ["0x0DDBC", "e0031faa"],
            ["0x0DDC4", "22038052"],
        ],
        "QcomWDogDxe": [["0x02378", "00008052c0035fd6"]],
    }
    assert cfg["verify"].get("dxe_binary_patches") == expected_patches, (
        "xiaomi-fuxi must keep the reviewed 7-driver / 14-point minimal Post-ABL patch set"
    )

    inner_by_guid = {entry["guid"].lower(): entry for entry in inner["files"]}
    project_guid = "0a8d6360-7ef3-11ea-b20f-b3a524584400"
    omitted = {guid.lower() for guid in (cfg["verify"].get("omitted_dxe_guids") or [])}
    required = {
        guid.lower()
        for guid in (cfg["verify"].get("required_dxe_guids") or {}).values()
    }
    assert (
        project_guid in omitted
        and project_guid not in required
        and project_guid not in inner_by_guid
    ), (
        "fuxi stock ProjectInfoDxe fails post-ABL ADC read (Device Error); "
        "it must stay omitted with QcomCharger 0x07F04 fallback"
    )

    ufs_guid = "0d35cd8e-97ea-4f9a-96af-0f0d89f76567"
    ufs_file = inner_by_guid[ufs_guid]
    ufs_pe = next(
        section["data"]
        for section in ufs_file["sections"]
        if section["type"] in (0x10, 0x12)
    )
    expected_ufs_sha = cfg["firmware_extract"]["patched_dxe_sha256"]["UFSDxe"].lower()
    assert hashlib.sha256(ufs_pe).hexdigest() == expected_ufs_sha, (
        "Packaged UFSDxe does not match the locked minimal 2-point patched binary"
    )

    assert b"devinfo partition reports locked" in ll_pe, (
        "LinuxLoader is missing upstream StockABL unlock handoff reconciliation"
    )
    assert b"devinfo+abl" not in ll_pe, (
        "LinuxLoader must not reintroduce the legacy custom devinfo+abl patch"
    )

    pei_file = next(entry for entry in outer["files"] if entry["type"] == 3)
    pei_pe = next(
        section["data"]
        for section in pei_file["sections"]
        if section["type"] in (0x10, 0x12)
    )
    assert b"PlatformPeim: HOB BAD" in pei_pe and b"PlatformPeim: HOB OK" in pei_pe, (
        "PeiUniCore is missing the bounded FV2 HOB traversal markers"
    )

    return {"fuxi_upstream_profile": "verified"}
