#!/usr/bin/env python3
"""Resolve CI build matrices and Nightly selective build plans.

Supports two subcommands:
  - manual:  Resolve target firmware device matrix for build-firmware.yml / release.yml.
  - nightly: Analyze Git diff against the last successful Nightly baseline (or honor
             NIGHTLY_ALWAYS_BUILD_ALL / manual force_build_all) to decide which device
             firmware targets and/or Android OTA Bridge module need to be built.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path, PurePosixPath
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import device_config  # noqa: E402

UTC_PLUS_8 = timezone(timedelta(hours=8))

TRUTHY_VALUES = {"1", "true", "yes", "on"}

# Global firmware shared files (changes trigger all configured devices).
GLOBAL_FIRMWARE_FILES = {
    "config/devices/qcom_dxe_guids.json",
    "scripts/build.sh",
    "scripts/build_device.sh",
    "scripts/device_config.py",
    "scripts/extract_dxe.py",
    "scripts/firmware_archive.py",
    "scripts/gen_fastboot_oem_help.py",
    "scripts/gen_noavb_vbh_header.py",
    "scripts/gen_pabl_i18n.py",
    "scripts/init_mu_submodules.sh",
    "scripts/no_avb_preinit.c",
    "scripts/package_release.py",
    "scripts/payload_extract.py",
    "scripts/requirements.lock.txt",
    "scripts/setup_wsl_env.sh",
    "scripts/verify_rebuilt_images.py",
    "VERSION",
    "LICENSE",
    "THIRD_PARTY_NOTICES.md",
    ".github/workflows/build-firmware.yml",
}

# Cross-cutting files shared by both firmware builds and android_ota/build_module.sh.
CROSS_CUTTING_OTA_FILES = {
    "src_overlay/Platforms/QcomModulePkg/Library/avb/NoAvbStockVbhRecord.c",
    "scripts/gen_noavb_vbh_header.py",
    "scripts/build.sh",
    "VERSION",
    "LICENSE",
    "THIRD_PARTY_NOTICES.md",
}

CROSS_CUTTING_OTA_PREFIXES = (
    "src_overlay/Platforms/QcomModulePkg/Include/",
)

OTA_ONLY_FILES = {
    ".github/workflows/build-ota.yml",
}

OTA_PREFIXES = (
    "android_ota/",
)

GLOBAL_FIRMWARE_PACKAGES = {"AndromedaPkg", "QcomModulePkg"}


def is_truthy(value: str | bool | None) -> bool:
    if isinstance(value, bool):
        return value
    if value is None:
        return False
    return str(value).strip().lower() in TRUTHY_VALUES


def load_all_devices(repo_root: Path | None = None) -> dict[str, dict[str, Any]]:
    """Load all device configs under config/devices/<soc>/<device>.json."""
    if repo_root is None or repo_root.resolve() == ROOT:
        specs = device_config.list_device_specs()
        return {spec: device_config.load_device_spec(spec) for spec in specs}

    devices_dir = repo_root / "config" / "devices"
    if not devices_dir.is_dir():
        return {}
    result: dict[str, dict[str, Any]] = {}
    for soc_dir in sorted(devices_dir.iterdir(), key=lambda p: p.name):
        if not soc_dir.is_dir():
            continue
        for cfg_path in sorted(soc_dir.glob("*.json"), key=lambda p: p.name):
            spec = f"{soc_dir.name}/{cfg_path.stem}"
            data = json.loads(cfg_path.read_text(encoding="utf-8"))
            if data.get("experimental") or data.get("analysis_only"):
                continue
            data["_config_path"] = str(cfg_path)
            result[spec] = data
    return result


def build_device_matrix(
    specs: list[str],
    *,
    all_devices: dict[str, dict[str, Any]],
    repo_root: Path,
    has_seed_token: bool,
    strict_seeds: bool,
    seed_repo: str,
    seed_tag: str,
) -> tuple[list[dict[str, Any]], list[str]]:
    """Build GitHub Actions matrix objects and handle seed-token availability."""
    matrix: list[dict[str, Any]] = []
    skipped_seed_specs: list[str] = []

    for spec in specs:
        if spec not in all_devices:
            available = ", ".join(sorted(all_devices)) or "<none>"
            raise SystemExit(f"ERROR: Unknown device spec '{spec}' (available: {available})")
        cfg = all_devices[spec]
        ext = cfg.get("firmware_extract") or {}
        overlay_bin_dir = (
            repo_root
            / "src_overlay"
            / "Platforms"
            / cfg["package"]
            / "Device"
            / cfg["device"]
            / "Binaries"
        )
        needs_seed = bool(ext) and not overlay_bin_dir.is_dir()
        seed_asset = ext.get("seed_asset") or f"{cfg['soc']}-{cfg['device']}.tar.xz"
        if needs_seed and not has_seed_token:
            skipped_seed_specs.append(spec)
            continue
        matrix.append(
            {
                "spec": spec,
                "soc": cfg["soc"],
                "device": cfg["device"],
                "slug": f"{cfg['soc']}-{cfg['device']}",
                "product_tag": cfg["product_tag"],
                "needs_seed": needs_seed,
                "seed_asset": seed_asset if needs_seed else "",
                "baseline_version": str(ext.get("baseline_version") or ""),
            }
        )

    if skipped_seed_specs and strict_seeds:
        raise SystemExit(
            f"ERROR: Target device(s) {skipped_seed_specs} require private firmware seed bundles "
            f"from '{seed_repo}' (release tag '{seed_tag}'), but Actions secret 'FW_SEED_GH_TOKEN' "
            f"is not configured.\n"
            f"Create a Fine-grained PAT with 'Contents: Read-only' permission on '{seed_repo}' "
            f"and save it as repository secret 'FW_SEED_GH_TOKEN'."
        )

    return matrix, skipped_seed_specs


def classify_changed_paths(
    changed_paths: list[str],
    all_devices: dict[str, dict[str, Any]],
) -> dict[str, Any]:
    """Classify changed repository-relative POSIX paths into build targets.

    Returns a dictionary containing:
      - all_firmware: bool (global firmware shared layer changed)
      - matched_devices: sorted list of affected <soc>/<device> specs
      - build_ota: bool
      - deleted_devices: sorted list of deleted <soc>/<device> config specs
      - reasons: dict mapping bucket -> list of sample trigger paths
      - ignored_count: int
    """
    all_specs = sorted(all_devices.keys())
    all_firmware = False
    build_ota = False
    matched_devices: set[str] = set()
    deleted_devices: set[str] = set()
    reasons: dict[str, list[str]] = {
        "global_firmware": [],
        "platform_shared": [],
        "device_specific": [],
        "ota_module": [],
        "ignored": [],
    }

    for raw_path in changed_paths:
        path = raw_path.strip().replace("\\", "/")
        if not path:
            continue
        while path.startswith("./"):
            path = path[2:]
        parts = PurePosixPath(path).parts
        if not parts:
            continue

        matched_any = False

        # 1. Cross-cutting OTA checks (do not early-continue; may also match firmware rules below).
        if path in CROSS_CUTTING_OTA_FILES or any(path.startswith(p) for p in CROSS_CUTTING_OTA_PREFIXES):
            build_ota = True
            reasons["ota_module"].append(path)
            matched_any = True

        # 2. Pure OTA module paths.
        if path in OTA_ONLY_FILES or any(path.startswith(p) for p in OTA_PREFIXES):
            build_ota = True
            if path not in reasons["ota_module"]:
                reasons["ota_module"].append(path)
            continue

        # 3. Global firmware shared files.
        if path in GLOBAL_FIRMWARE_FILES:
            all_firmware = True
            reasons["global_firmware"].append(path)
            continue

        # 4. Per-device JSON configs: config/devices/<soc>/<device>.json
        if len(parts) == 4 and parts[0] == "config" and parts[1] == "devices" and parts[3].endswith(".json"):
            spec = f"{parts[2]}/{parts[3][:-5]}"
            if spec in all_devices:
                matched_devices.add(spec)
                reasons["device_specific"].append(f"{path} -> {spec}")
            else:
                deleted_devices.add(spec)
                reasons["ignored"].append(f"{path} (deleted device)")
            continue

        # 4b. Per-device scripts and ASM patch payloads: scripts/devices/<device>/...
        if len(parts) >= 3 and parts[0] == "scripts" and parts[1] == "devices":
            dev_name = parts[2]
            hits = [
                spec
                for spec, cfg in all_devices.items()
                if cfg.get("device") == dev_name
            ]
            if hits:
                matched_devices.update(hits)
                reasons["device_specific"].append(f"{path} -> {', '.join(sorted(hits))}")
            else:
                reasons["ignored"].append(f"{path} (no matching active device)")
            continue

        # 5. src_overlay/Platforms/...
        if len(parts) >= 3 and parts[0] == "src_overlay" and parts[1] == "Platforms":
            pkg = parts[2]
            if pkg in GLOBAL_FIRMWARE_PACKAGES:
                all_firmware = True
                reasons["global_firmware"].append(path)
                continue

            if len(parts) >= 5 and parts[3] == "Device":
                dev_name = parts[4]
                hits = [
                    spec
                    for spec, cfg in all_devices.items()
                    if cfg.get("package") == pkg and cfg.get("device") == dev_name
                ]
                if hits:
                    matched_devices.update(hits)
                    reasons["device_specific"].append(f"{path} -> {', '.join(sorted(hits))}")
                else:
                    reasons["ignored"].append(f"{path} (no matching active device)")
                continue

            # Package-level shared file (e.g. WaipioPkg/Waipio.fdf or PakalaPkg/PakalaNoSb.dsc).
            pkg_hits = [spec for spec, cfg in all_devices.items() if cfg.get("package") == pkg]
            if pkg_hits:
                matched_devices.update(pkg_hits)
                reasons["platform_shared"].append(f"{path} -> package={pkg} ({len(pkg_hits)} devices)")
            else:
                all_firmware = True
                reasons["global_firmware"].append(f"{path} (unknown package {pkg})")
            continue

        # 6. src_overlay/Silicon/...
        if len(parts) >= 2 and parts[0] == "src_overlay" and parts[1] == "Silicon":
            if len(parts) >= 4 and parts[2] == "QC":
                sil_lower = parts[3].lower()
                seed_prefix = f"silicon/qc/{sil_lower}/"
                sil_hits = [
                    spec
                    for spec, cfg in all_devices.items()
                    if str(cfg.get("silicon", "")).lower() == sil_lower
                    or str(cfg.get("silicon_seed_from") or "").lower().startswith(seed_prefix)
                ]
                if sil_hits:
                    matched_devices.update(sil_hits)
                    reasons["platform_shared"].append(f"{path} -> silicon={parts[3]} ({len(sil_hits)} devices)")
                else:
                    all_firmware = True
                    reasons["global_firmware"].append(f"{path} (unknown silicon {parts[3]})")
            else:
                all_firmware = True
                reasons["global_firmware"].append(path)
            continue

        # 7. src_overlay/build_cfg/...
        if len(parts) >= 2 and parts[0] == "src_overlay" and parts[1] == "build_cfg":
            if len(parts) == 3 and parts[2].endswith(".json"):
                stem = parts[2][:-5].lower()
                cfg_hits = [
                    spec
                    for spec, cfg in all_devices.items()
                    if str(cfg.get("soc", "")).lower() == stem
                    or str(cfg.get("silicon", "")).lower() == stem
                ]
                if cfg_hits:
                    matched_devices.update(cfg_hits)
                    reasons["platform_shared"].append(f"{path} -> build_cfg={stem} ({len(cfg_hits)} devices)")
                else:
                    all_firmware = True
                    reasons["global_firmware"].append(f"{path} (unmapped build_cfg)")
            else:
                all_firmware = True
                reasons["global_firmware"].append(path)
            continue

        # 8. Any other file under src_overlay/ (excluding ignored patches/).
        if parts[0] == "src_overlay":
            if len(parts) >= 2 and parts[1] == "patches":
                reasons["ignored"].append(path)
            else:
                all_firmware = True
                reasons["global_firmware"].append(path)
            continue

        if not matched_any:
            reasons["ignored"].append(path)

    final_devices = all_specs if all_firmware else sorted(matched_devices)
    return {
        "all_firmware": all_firmware,
        "matched_devices": final_devices,
        "build_ota": build_ota,
        "deleted_devices": sorted(deleted_devices),
        "reasons": reasons,
        "ignored_count": len(reasons["ignored"]),
    }


def run_git(repo_root: Path, args: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", "-C", str(repo_root), "-c", f"safe.directory={repo_root}", *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def resolve_git_commit(repo_root: Path, ref: str) -> str:
    res = run_git(repo_root, ["rev-parse", "--verify", f"{ref}^{{commit}}"])
    if res.returncode != 0:
        return ""
    return res.stdout.strip()


def resolve_latest_nightly_baseline(repo_root: Path, tag_prefix: str) -> tuple[str, str]:
    """Resolve the latest immutable '<prefix>-*' tag commit, falling back to legacy '<prefix>'."""
    prefix = tag_prefix.strip().rstrip("-") or "nightly"
    res = run_git(
        repo_root,
        [
            "for-each-ref",
            "--format=%(creatordate:unix)\t%(refname:short)",
            f"refs/tags/{prefix}-*",
        ],
    )
    candidates: list[tuple[int, str]] = []
    if res.returncode == 0:
        for raw_line in res.stdout.splitlines():
            line = raw_line.strip()
            if not line or "\t" not in line:
                continue
            ts_str, tag_name = line.split("\t", 1)
            try:
                ts = int(ts_str.strip())
            except ValueError:
                ts = 0
            tag_name = tag_name.strip()
            if tag_name:
                candidates.append((ts, tag_name))

    candidates.sort(key=lambda item: (item[0], item[1]), reverse=True)
    for _, tag_name in candidates:
        sha = resolve_git_commit(repo_root, f"refs/tags/{tag_name}")
        if sha:
            return sha, tag_name

    legacy_sha = resolve_git_commit(repo_root, f"refs/tags/{prefix}")
    if legacy_sha:
        return legacy_sha, prefix
    return "", ""


def is_ancestor(repo_root: Path, ancestor_sha: str, descendant_sha: str) -> bool:
    res = run_git(repo_root, ["merge-base", "--is-ancestor", ancestor_sha, descendant_sha])
    return res.returncode == 0


def git_changed_files(repo_root: Path, base_sha: str, head_sha: str) -> list[str]:
    res = run_git(repo_root, ["diff", "--name-only", "--no-renames", f"{base_sha}..{head_sha}"])
    if res.returncode != 0:
        raise RuntimeError(f"git diff failed ({base_sha}..{head_sha}): {res.stderr.strip()}")
    return [line.strip() for line in res.stdout.splitlines() if line.strip()]


def write_github_outputs(path_str: str, outputs: dict[str, str]) -> None:
    if not path_str:
        return
    out_path = Path(path_str)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("a", encoding="utf-8", newline="\n") as fh:
        for key, value in outputs.items():
            if "\n" in value:
                raise ValueError(f"Multiline output not supported for key {key!r}")
            fh.write(f"{key}={value}\n")


def append_step_summary(path_str: str, markdown: str) -> None:
    if not path_str or not markdown:
        return
    summary_path = Path(path_str)
    summary_path.parent.mkdir(parents=True, exist_ok=True)
    with summary_path.open("a", encoding="utf-8", newline="\n") as fh:
        fh.write(markdown)
        if not markdown.endswith("\n"):
            fh.write("\n")


def read_version_name(repo_root: Path) -> str:
    return (repo_root / "VERSION").read_text(encoding="utf-8").strip()


def cmd_manual(args: argparse.Namespace) -> int:
    repo_root = Path(args.repo_root).resolve()
    all_devices = load_all_devices(repo_root)
    raw_devices = args.devices.strip()
    include_all = is_truthy(args.include_all_devices)
    has_seed_token = is_truthy(args.has_seed_token)
    strict_seeds = is_truthy(args.strict_seeds) or bool(raw_devices)
    repo_owner = args.repo_owner.strip() or "WASDDestroy"
    seed_repo = args.seed_repo.strip() or f"{repo_owner}/post-abl-fastboot-seeds"
    seed_tag = args.seed_tag.strip() or "seeds-v1"

    if raw_devices:
        specs: list[str] = []
        for part in raw_devices.split(","):
            s = part.strip()
            if s and s not in specs:
                specs.append(s)
        if not specs:
            raise SystemExit("ERROR: devices input did not contain any valid <soc>/<device> entries")
    elif include_all:
        specs = sorted(all_devices.keys())
    else:
        specs = [
            s
            for s in sorted(all_devices.keys())
            if all_devices[s].get("release", {}).get("generate_update_json", False)
        ]

    if not specs:
        raise SystemExit("ERROR: resolved target device matrix is empty")

    matrix, skipped_seed_specs = build_device_matrix(
        specs,
        all_devices=all_devices,
        repo_root=repo_root,
        has_seed_token=has_seed_token,
        strict_seeds=strict_seeds,
        seed_repo=seed_repo,
        seed_tag=seed_tag,
    )

    now_utc = datetime.now(timezone.utc)
    build_date = args.build_date.strip() or now_utc.strftime("%Y%m%d")
    build_timestamp = args.build_timestamp.strip() or now_utc.strftime("%Y-%m-%dT%H:%M:%SZ")
    version_name = read_version_name(repo_root)
    has_targets = "true" if matrix else "false"

    summary_lines: list[str] = []
    if skipped_seed_specs:
        msg = (
            f"Skipped seed-backed device target(s) `{', '.join(skipped_seed_specs)}` because "
            f"`FW_SEED_GH_TOKEN` is not configured (`seed_repo={seed_repo}`, `seed_tag={seed_tag}`)."
        )
        print("NOTICE:", msg)
        summary_lines.extend(["### Firmware Seed Notice", "", f"- {msg}", ""])

    summary_lines.extend(["### Firmware Build Targets", ""])
    if matrix:
        for item in matrix:
            summary_lines.append(f"- `{item['spec']}`")
    else:
        summary_lines.append("- *(none)*")
    summary_lines.append("")
    append_step_summary(args.github_step_summary, "\n".join(summary_lines))

    outputs = {
        "matrix": json.dumps(matrix, separators=(",", ":")),
        "has_targets": has_targets,
        "devices_csv": ",".join(item["spec"] for item in matrix),
        "seed_repo": seed_repo,
        "seed_tag": seed_tag,
        "build_date": build_date,
        "build_timestamp": build_timestamp,
        "version_name": version_name,
    }
    write_github_outputs(args.github_output, outputs)

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(outputs, indent=2) + "\n", encoding="utf-8")

    print("Resolved firmware matrix:", json.dumps(matrix, indent=2))
    print(f"Seed repository: {seed_repo}@{seed_tag} (token_configured={has_seed_token})")
    print("Version:", version_name)
    return 0


def cmd_nightly(args: argparse.Namespace) -> int:
    repo_root = Path(args.repo_root).resolve()
    all_devices = load_all_devices(repo_root)
    all_specs = sorted(all_devices.keys())

    always_build_all = is_truthy(args.always_build_all)
    force_build_all = is_truthy(args.force_build_all)
    dry_run = is_truthy(args.dry_run)
    has_seed_token = is_truthy(args.has_seed_token)
    repo_owner = args.repo_owner.strip() or "WASDDestroy"
    seed_repo = args.seed_repo.strip() or f"{repo_owner}/post-abl-fastboot-seeds"
    seed_tag = args.seed_tag.strip() or "seeds-v1"

    head_sha = resolve_git_commit(repo_root, args.head_sha.strip() or "HEAD")
    if not head_sha:
        raise SystemExit(f"ERROR: Could not resolve head commit '{args.head_sha}'")

    explicit_base = args.base_sha.strip()
    nightly_tag_prefix = (args.nightly_tag_prefix.strip() or args.nightly_tag.strip() or "nightly").rstrip("-")
    if explicit_base:
        resolved_base_sha = resolve_git_commit(repo_root, explicit_base)
        resolved_base_tag = ""
    else:
        resolved_base_sha, resolved_base_tag = resolve_latest_nightly_baseline(repo_root, nightly_tag_prefix)

    changed_paths: list[str] = []
    classification: dict[str, Any] | None = None
    planned_devices: list[str] = []
    planned_ota = False

    if force_build_all:
        reason = "manual-force-all"
        planned_devices = list(all_specs)
        planned_ota = True
    elif always_build_all:
        reason = "always-build-all"
        planned_devices = list(all_specs)
        planned_ota = True
    elif not resolved_base_sha:
        reason = "bootstrap-no-baseline"
        planned_devices = list(all_specs)
        planned_ota = True
    elif not is_ancestor(repo_root, resolved_base_sha, head_sha):
        reason = "baseline-unreachable"
        planned_devices = list(all_specs)
        planned_ota = True
    elif resolved_base_sha == head_sha:
        reason = "no-new-commits"
        planned_devices = []
        planned_ota = False
    else:
        changed_paths = git_changed_files(repo_root, resolved_base_sha, head_sha)
        classification = classify_changed_paths(changed_paths, all_devices)
        planned_devices = classification["matched_devices"]
        planned_ota = bool(classification["build_ota"])
        reason = "changed-files" if (planned_devices or planned_ota) else "no-relevant-changes"

    matrix, skipped_seed_specs = build_device_matrix(
        planned_devices,
        all_devices=all_devices,
        repo_root=repo_root,
        has_seed_token=has_seed_token,
        strict_seeds=False,
        seed_repo=seed_repo,
        seed_tag=seed_tag,
    )

    now_utc = datetime.now(timezone.utc)
    now_cst = now_utc.astimezone(UTC_PLUS_8)
    build_date = args.build_date.strip() or now_cst.strftime("%Y%m%d")
    build_timestamp = args.build_timestamp.strip() or now_utc.strftime("%Y-%m-%dT%H:%M:%SZ")
    version_name = read_version_name(repo_root)

    effective_devices = [] if dry_run else matrix
    effective_ota = False if dry_run else planned_ota
    should_publish = (not dry_run) and (bool(effective_devices) or effective_ota)

    baseline_summary = (
        f"- Baseline commit: `{resolved_base_sha[:7]}`"
        + (f" (tag `{resolved_base_tag}`)" if resolved_base_tag else "")
        if resolved_base_sha
        else "- Baseline commit: *(none — bootstrap full build)*"
    )
    summary_lines = [
        "### Nightly Build Plan",
        "",
        f"- Reason: `{reason}`" + (" *(dry-run: execution skipped)*" if dry_run else ""),
        f"- Head commit: `{head_sha[:7]}` (`{head_sha}`)",
        baseline_summary,
        f"- `NIGHTLY_ALWAYS_BUILD_ALL`: `{str(always_build_all).lower()}`",
        f"- Nightly date (UTC+8): `{build_date}`",
        f"- Planned firmware devices ({len(matrix)}): "
        + (", ".join(f"`{m['spec']}`" for m in matrix) if matrix else "*(none)*"),
        f"- Planned OTA module: `{'yes' if planned_ota else 'no'}`",
        "",
    ]

    if skipped_seed_specs:
        summary_lines.extend(
            [
                "#### Firmware Seed Notice",
                "",
                f"- Skipped seed-backed device(s) `{', '.join(skipped_seed_specs)}` because `FW_SEED_GH_TOKEN` is not configured.",
                "",
            ]
        )

    if classification is not None:
        summary_lines.append("#### Change Classification")
        summary_lines.append("")
        summary_lines.append(f"- Total changed files in diff: `{len(changed_paths)}`")
        for label, key in (
            ("Global firmware shared", "global_firmware"),
            ("Platform/Silicon shared", "platform_shared"),
            ("Device-specific", "device_specific"),
            ("OTA module", "ota_module"),
        ):
            items = classification["reasons"][key]
            if items:
                preview = ", ".join(f"`{x}`" for x in items[:10])
                more = f" (+{len(items) - 10} more)" if len(items) > 10 else ""
                summary_lines.append(f"- {label}: {preview}{more}")
        if classification["deleted_devices"]:
            summary_lines.append(
                "- Deleted device profile(s): "
                + ", ".join(f"`{d}`" for d in classification["deleted_devices"])
            )
        summary_lines.append(f"- Ignored non-build files: `{classification['ignored_count']}`")
        summary_lines.append("")

    append_step_summary(args.github_step_summary, "\n".join(summary_lines))

    outputs = {
        "matrix": json.dumps(effective_devices, separators=(",", ":")),
        "devices_csv": ",".join(item["spec"] for item in effective_devices),
        "planned_devices_csv": ",".join(item["spec"] for item in matrix),
        "has_firmware_targets": "true" if effective_devices else "false",
        "build_ota": "true" if effective_ota else "false",
        "planned_ota": "true" if planned_ota else "false",
        "should_publish": "true" if should_publish else "false",
        "dry_run": "true" if dry_run else "false",
        "reason": reason,
        "base_sha": resolved_base_sha,
        "base_tag": resolved_base_tag,
        "head_sha": head_sha,
        "seed_repo": seed_repo,
        "seed_tag": seed_tag,
        "build_date": build_date,
        "build_timestamp": build_timestamp,
        "version_name": version_name,
    }
    write_github_outputs(args.github_output, outputs)

    result_obj = {
        **outputs,
        "planned_devices": [item["spec"] for item in matrix],
        "skipped_seed_specs": skipped_seed_specs,
        "changed_files_count": len(changed_paths),
        "classification": classification,
    }
    if args.json_out:
        Path(args.json_out).write_text(json.dumps(result_obj, indent=2) + "\n", encoding="utf-8")

    print(json.dumps(result_obj, indent=2))
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Resolve CI build plans and matrices.")
    sub = parser.add_subparsers(dest="command", required=True)

    p_manual = sub.add_parser("manual", help="Resolve manual/release firmware device matrix")
    p_manual.add_argument("--repo-root", default=str(ROOT))
    p_manual.add_argument("--devices", default="")
    p_manual.add_argument("--include-all-devices", default="false")
    p_manual.add_argument("--strict-seeds", default="false")
    p_manual.add_argument("--has-seed-token", default="false")
    p_manual.add_argument("--seed-repo", default="")
    p_manual.add_argument("--seed-tag", default="")
    p_manual.add_argument("--repo-owner", default="WASDDestroy")
    p_manual.add_argument("--build-date", default="")
    p_manual.add_argument("--build-timestamp", default="")
    p_manual.add_argument("--github-output", default=os.environ.get("GITHUB_OUTPUT", ""))
    p_manual.add_argument("--github-step-summary", default=os.environ.get("GITHUB_STEP_SUMMARY", ""))
    p_manual.add_argument("--json-out", default="")
    p_manual.set_defaults(func=cmd_manual)

    p_nightly = sub.add_parser("nightly", help="Resolve selective Nightly build plan")
    p_nightly.add_argument("--repo-root", default=str(ROOT))
    p_nightly.add_argument("--head-sha", default="HEAD")
    p_nightly.add_argument("--base-sha", default="")
    p_nightly.add_argument("--nightly-tag-prefix", default="nightly")
    p_nightly.add_argument("--nightly-tag", default="")
    p_nightly.add_argument("--always-build-all", default="false")
    p_nightly.add_argument("--force-build-all", default="false")
    p_nightly.add_argument("--dry-run", default="false")
    p_nightly.add_argument("--has-seed-token", default="false")
    p_nightly.add_argument("--seed-repo", default="")
    p_nightly.add_argument("--seed-tag", default="")
    p_nightly.add_argument("--repo-owner", default="WASDDestroy")
    p_nightly.add_argument("--build-date", default="")
    p_nightly.add_argument("--build-timestamp", default="")
    p_nightly.add_argument("--github-output", default=os.environ.get("GITHUB_OUTPUT", ""))
    p_nightly.add_argument("--github-step-summary", default=os.environ.get("GITHUB_STEP_SUMMARY", ""))
    p_nightly.add_argument("--json-out", default="")
    p_nightly.set_defaults(func=cmd_nightly)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
