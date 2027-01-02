#!/usr/bin/env python3
"""Publish a new immutable-tag Nightly GitHub Pre-release with incremental asset carryover.

Behavior:
  - Finds the previous Nightly Pre-release (matching '<prefix>-*' or legacy '<prefix>').
  - Preserves existing assets for untouched devices/components by downloading, SHA-256
    verifying, and carrying them forward into the new Pre-release.
  - Replaces assets only for devices/components rebuilt in the current run and drops
    assets belonging to deleted device profiles.
  - Creates a brand-new immutable Git tag ('<prefix>-YYYYMMDD-<short_sha>', never
    force-pushed) and a brand-new GitHub Pre-release so GitHub's published date always
    reflects the actual build date and local Git pulls never hit tag conflicts.
  - Merges SHA256SUMS.txt and embeds a compact JSON provenance block in the release notes
    so subsequent runs know the exact build date and commit of every live asset.
  - After the new Pre-release is published, prunes superseded Nightly Pre-releases (and
    their remote tags, including the legacy rolling 'nightly' tag) beyond retain_count.
  - Never modifies update.json.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import device_config  # noqa: E402

STATE_START_MARKER = "<!-- pabl-nightly-state:"
STATE_END_MARKER = "-->"
DEVICE_IMG_RE = re.compile(r"^PABL-FB_([A-Za-z0-9._-]+)_([0-9]{8})\.img$")
DEVICE_INTERM_RE = re.compile(r"^PABL-FB_([A-Za-z0-9._-]+)_([0-9]{8})_intermediates\.zip$")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_build_meta_env(path: Path) -> dict[str, str]:
    data: dict[str, str] = {}
    for raw_line in path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, val = line.split("=", 1)
        key = key.strip()
        try:
            tokens = shlex.split(val)
            parsed = tokens[0] if tokens else ""
        except ValueError:
            parsed = val.strip().strip("'\"")
        data[key] = parsed
    return data


def parse_sha256sums(text: str) -> dict[str, str]:
    sums: dict[str, str] = {}
    for line in text.replace("\r\n", "\n").splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        parts = stripped.split()
        if len(parts) >= 2 and re.fullmatch(r"[0-9a-fA-F]{64}", parts[0]):
            sums[parts[1]] = parts[0].lower()
    return sums


def extract_state_from_body(body: str) -> dict[str, Any]:
    if not body:
        return {}
    start = body.find(STATE_START_MARKER)
    if start < 0:
        return {}
    payload_start = start + len(STATE_START_MARKER)
    end = body.find(STATE_END_MARKER, payload_start)
    if end < 0:
        return {}
    raw = body[payload_start:end].strip()
    try:
        parsed = json.loads(raw)
        return parsed if isinstance(parsed, dict) else {}
    except json.JSONDecodeError:
        return {}


def collect_staged_devices(staged_devices_dir: Path | None) -> dict[str, dict[str, Any]]:
    devices: dict[str, dict[str, Any]] = {}
    if not staged_devices_dir or not staged_devices_dir.is_dir():
        return devices
    for meta_file in sorted(staged_devices_dir.rglob("BUILD_META.env")):
        meta = parse_build_meta_env(meta_file)
        spec = meta.get("DEVICE_SPEC", "").strip()
        product_tag = meta.get("PRODUCT_TAG", "").strip()
        img_name = meta.get("IMG_NAME", "").strip()
        interm_zip = meta.get("INTERMEDIATES_ZIP", "").strip()
        if not spec or not product_tag or not img_name:
            raise RuntimeError(f"Incomplete BUILD_META.env at {meta_file}: {meta}")
        dev_dir = meta_file.parent
        img_path = dev_dir / img_name
        interm_path = dev_dir / interm_zip if interm_zip else None
        if not img_path.is_file():
            raise RuntimeError(f"Missing staged image {img_path} referenced by {meta_file}")
        if interm_path is not None and not interm_path.is_file():
            raise RuntimeError(f"Missing staged intermediates zip {interm_path} referenced by {meta_file}")
        devices[spec] = {
            "spec": spec,
            "product_tag": product_tag,
            "img_name": img_name,
            "img_path": img_path,
            "img_sha256": sha256_file(img_path),
            "intermediates_zip": interm_zip,
            "intermediates_path": interm_path,
            "intermediates_sha256": sha256_file(interm_path) if interm_path else "",
            "short_sha": meta.get("SHORT_SHA", ""),
            "build_date_utc": meta.get("BUILD_DATE_UTC", ""),
            "llvm_version": meta.get("LLVM_VERSION", ""),
            "gcc_version": meta.get("GCC_VERSION", ""),
            "gpt_tool_path": (dev_dir / "gpt_tool.py") if (dev_dir / "gpt_tool.py").is_file() else None,
        }
    return devices


def is_nightly_tag(tag_name: str, tag_prefix: str) -> bool:
    prefix = tag_prefix.strip().rstrip("-") or "nightly"
    return tag_name == prefix or tag_name.startswith(f"{prefix}-")


def compute_asset_plan(
    *,
    existing_assets: set[str],
    existing_state: dict[str, Any],
    existing_sums: dict[str, str],
    active_product_tags: set[str],
    rebuilt_devices: dict[str, dict[str, Any]],
    rebuilt_ota_path: Path | None,
    rebuilt_gpt_tool_path: Path | None,
    build_date: str,
    build_timestamp: str,
    head_sha: str,
    version_name: str,
) -> tuple[dict[str, Any], list[str], list[str], dict[str, str], list[Path]]:
    """Compute next state, stale assets, preserved carryover assets, merged SHA256SUMS, and upload list."""
    short_sha = head_sha[:7]
    prev_devices = existing_state.get("devices") if isinstance(existing_state.get("devices"), dict) else {}
    prev_ota = existing_state.get("ota_module") if isinstance(existing_state.get("ota_module"), dict) else None
    prev_gpt = existing_state.get("gpt_tool") if isinstance(existing_state.get("gpt_tool"), dict) else None

    new_upload_paths: dict[str, Path] = {}
    new_sums: dict[str, str] = {}
    rebuilt_tags = {info["product_tag"] for info in rebuilt_devices.values()}

    # 1. Stage newly built files.
    next_devices: dict[str, dict[str, Any]] = {}
    for spec, info in sorted(rebuilt_devices.items()):
        img_name = info["img_name"]
        new_upload_paths[img_name] = info["img_path"]
        new_sums[img_name] = info["img_sha256"]

        interm_name = info["intermediates_zip"]
        if interm_name and info["intermediates_path"]:
            new_upload_paths[interm_name] = info["intermediates_path"]
            new_sums[interm_name] = info["intermediates_sha256"]

        next_devices[spec] = {
            "spec": spec,
            "product_tag": info["product_tag"],
            "img_name": img_name,
            "img_sha256": info["img_sha256"],
            "intermediates_zip": interm_name,
            "intermediates_sha256": info["intermediates_sha256"],
            "build_date": build_date,
            "build_timestamp": build_timestamp,
            "commit": short_sha,
            "version": version_name,
        }

    # 2. Identify stale assets on the existing release to delete after upload.
    stale_assets: list[str] = []
    for asset_name in sorted(existing_assets):
        if asset_name in new_upload_paths or asset_name == "SHA256SUMS.txt":
            continue
        m_img = DEVICE_IMG_RE.match(asset_name)
        m_int = DEVICE_INTERM_RE.match(asset_name)
        matched_tag = m_img.group(1) if m_img else (m_int.group(1) if m_int else "")
        if matched_tag:
            if matched_tag in rebuilt_tags or (active_product_tags and matched_tag not in active_product_tags):
                stale_assets.append(asset_name)

    stale_set = set(stale_assets)

    # 3. Preserve untouched devices whose assets still live on the release.
    for spec, prev in sorted(prev_devices.items()):
        if spec in next_devices or not isinstance(prev, dict):
            continue
        tag = str(prev.get("product_tag") or "")
        img_name = str(prev.get("img_name") or "")
        interm_name = str(prev.get("intermediates_zip") or "")
        if active_product_tags and tag and tag not in active_product_tags:
            continue
        if img_name and img_name in existing_assets and img_name not in stale_set:
            preserved = dict(prev)
            if not preserved.get("img_sha256") and img_name in existing_sums:
                preserved["img_sha256"] = existing_sums[img_name]
            if interm_name and interm_name in existing_assets and interm_name not in stale_set:
                if not preserved.get("intermediates_sha256") and interm_name in existing_sums:
                    preserved["intermediates_sha256"] = existing_sums[interm_name]
            else:
                preserved["intermediates_zip"] = ""
                preserved["intermediates_sha256"] = ""
            next_devices[spec] = preserved

    # 4. Handle OTA module asset.
    next_ota: dict[str, Any] | None = None
    if rebuilt_ota_path is not None:
        ota_sha = sha256_file(rebuilt_ota_path)
        new_upload_paths["pabl_ota_bridge.zip"] = rebuilt_ota_path
        new_sums["pabl_ota_bridge.zip"] = ota_sha
        next_ota = {
            "asset": "pabl_ota_bridge.zip",
            "sha256": ota_sha,
            "build_date": build_date,
            "build_timestamp": build_timestamp,
            "commit": short_sha,
            "version": version_name,
        }
    elif prev_ota and "pabl_ota_bridge.zip" in existing_assets:
        next_ota = dict(prev_ota)
        if not next_ota.get("sha256") and "pabl_ota_bridge.zip" in existing_sums:
            next_ota["sha256"] = existing_sums["pabl_ota_bridge.zip"]
    elif "pabl_ota_bridge.zip" in existing_assets:
        next_ota = {
            "asset": "pabl_ota_bridge.zip",
            "sha256": existing_sums.get("pabl_ota_bridge.zip", ""),
            "build_date": "unknown",
            "build_timestamp": "",
            "commit": "unknown",
            "version": "",
        }

    # 5. Handle gpt_tool.py helper.
    next_gpt: dict[str, Any] | None = None
    if rebuilt_gpt_tool_path is not None and rebuilt_gpt_tool_path.is_file():
        gpt_sha = sha256_file(rebuilt_gpt_tool_path)
        new_upload_paths["gpt_tool.py"] = rebuilt_gpt_tool_path
        new_sums["gpt_tool.py"] = gpt_sha
        next_gpt = {
            "asset": "gpt_tool.py",
            "sha256": gpt_sha,
            "build_date": build_date,
            "commit": short_sha,
        }
    elif prev_gpt and "gpt_tool.py" in existing_assets:
        next_gpt = dict(prev_gpt)
        if not next_gpt.get("sha256") and "gpt_tool.py" in existing_sums:
            next_gpt["sha256"] = existing_sums["gpt_tool.py"]
    elif "gpt_tool.py" in existing_assets:
        next_gpt = {
            "asset": "gpt_tool.py",
            "sha256": existing_sums.get("gpt_tool.py", ""),
            "build_date": "unknown",
            "commit": "unknown",
        }

    # 6. Merge SHA256SUMS across preserved live assets + newly uploaded assets.
    preserved_assets = sorted((existing_assets - stale_set - {"SHA256SUMS.txt"}) - set(new_upload_paths.keys()))
    live_assets = set(preserved_assets) | set(new_upload_paths.keys())
    merged_sums: dict[str, str] = {}
    for name in sorted(live_assets):
        if name in new_sums:
            merged_sums[name] = new_sums[name]
        elif name in existing_sums:
            merged_sums[name] = existing_sums[name]

    # Also backfill from state if existing_sums lacked an entry.
    for dev in next_devices.values():
        if dev.get("img_name") in live_assets and dev["img_name"] not in merged_sums and dev.get("img_sha256"):
            merged_sums[dev["img_name"]] = dev["img_sha256"]
        iz = dev.get("intermediates_zip")
        if iz and iz in live_assets and iz not in merged_sums and dev.get("intermediates_sha256"):
            merged_sums[iz] = dev["intermediates_sha256"]
    if next_ota and "pabl_ota_bridge.zip" in live_assets and "pabl_ota_bridge.zip" not in merged_sums and next_ota.get("sha256"):
        merged_sums["pabl_ota_bridge.zip"] = next_ota["sha256"]
    if next_gpt and "gpt_tool.py" in live_assets and "gpt_tool.py" not in merged_sums and next_gpt.get("sha256"):
        merged_sums["gpt_tool.py"] = next_gpt["sha256"]

    next_state = {
        "schema": 1,
        "last_commit": head_sha,
        "last_build_date": build_date,
        "last_build_timestamp": build_timestamp,
        "devices": dict(sorted(next_devices.items())),
        "ota_module": next_ota,
        "gpt_tool": next_gpt,
    }
    upload_list = [new_upload_paths[name] for name in sorted(new_upload_paths.keys())]
    return next_state, stale_assets, preserved_assets, merged_sums, upload_list


def format_sha256sums(sums: dict[str, str]) -> str:
    lines = [f"{sums[name]}  {name}" for name in sorted(sums.keys()) if sums[name]]
    return "\n".join(lines) + ("\n" if lines else "")


def render_nightly_notes(
    *,
    state: dict[str, Any],
    merged_sums: dict[str, str],
    rebuilt_device_specs: set[str],
    rebuilt_ota: bool,
    reason: str,
    base_sha: str,
    head_sha: str,
    commit_subject: str,
    build_date: str,
    build_timestamp: str,
    version_name: str,
    repo: str,
    tag_name: str = "",
) -> str:
    short_sha = head_sha[:7]
    updated_items = sorted(rebuilt_device_specs) + (["ota_module"] if rebuilt_ota else [])
    lines = [
        "> [!WARNING]",
        "> Automated **Nightly** pre-release built from `main` with a unique immutable tag. Only targets whose relevant paths changed are rebuilt; untouched devices carry forward their latest verified nightly build. This pre-release does **not** update `main/update.json`.",
        "",
        f"## Nightly Build ({build_date}, UTC+8)",
        "",
        f"- Version base: `{version_name}`",
    ]
    if tag_name:
        lines.append(f"- Tag: `{tag_name}`")
    lines.extend(
        [
            f"- Latest commit: `{short_sha}` (`{head_sha}`) — {commit_subject}",
            f"- Trigger reason: `{reason}`",
        ]
    )
    if base_sha and base_sha != head_sha:
        compare_line = f"- Diff range: `{base_sha[:7]}..{short_sha}`"
        if repo:
            compare_line += f" ([compare](https://github.com/{repo}/compare/{base_sha}...{head_sha}))"
        lines.append(compare_line)
    lines.extend(
        [
            f"- Build Timestamp (UTC): `{build_timestamp}`",
            "- Rebuilt in this run: "
            + (", ".join(f"`{item}`" for item in updated_items) if updated_items else "*(none)*"),
            "",
            "### Current Nightly Assets",
            "",
            "| Target | Asset | Build Date (UTC+8) | Commit | Status |",
            "| --- | --- | --- | --- | --- |",
        ]
    )

    for spec, info in sorted((state.get("devices") or {}).items()):
        status = "Updated" if spec in rebuilt_device_specs else "Preserved"
        lines.append(
            f"| `{spec}` | `{info.get('img_name', '')}` | `{info.get('build_date', 'unknown')}` | "
            f"`{info.get('commit', 'unknown')}` | {status} |"
        )

    ota = state.get("ota_module")
    if isinstance(ota, dict):
        ota_status = "Updated" if rebuilt_ota else "Preserved"
        lines.append(
            f"| `ota_module` | `{ota.get('asset', 'pabl_ota_bridge.zip')}` | "
            f"`{ota.get('build_date', 'unknown')}` | `{ota.get('commit', 'unknown')}` | {ota_status} |"
        )

    gpt = state.get("gpt_tool")
    if isinstance(gpt, dict):
        lines.append(
            f"| `gpt_tool` | `{gpt.get('asset', 'gpt_tool.py')}` | "
            f"`{gpt.get('build_date', 'unknown')}` | `{gpt.get('commit', 'unknown')}` | Utility |"
        )

    sums_text = format_sha256sums(merged_sums)
    lines.extend(
        [
            "",
            "### SHA-256 Checksums",
            "```text",
            sums_text.rstrip("\n"),
            "```",
            "",
            f"{STATE_START_MARKER} {json.dumps(state, separators=(',', ':'), sort_keys=True)} {STATE_END_MARKER}",
            "",
        ]
    )
    return "\n".join(lines)


def run_cmd(cmd: list[str], *, check: bool = True) -> subprocess.CompletedProcess[str]:
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if check and res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\nstdout: {res.stdout}\nstderr: {res.stderr}"
        )
    return res


def list_nightly_releases(repo: str, tag_prefix: str) -> list[dict[str, Any]]:
    prefix = tag_prefix.strip().rstrip("-") or "nightly"
    res = run_cmd(
        [
            "gh",
            "release",
            "list",
            "--repo",
            repo,
            "--limit",
            "100",
            "--json",
            "tagName,isPrerelease,isDraft,publishedAt,createdAt",
        ],
        check=False,
    )
    items: list[dict[str, Any]] = []
    if res.returncode == 0 and res.stdout.strip():
        raw = json.loads(res.stdout)
        if isinstance(raw, list):
            for entry in raw:
                if not isinstance(entry, dict):
                    continue
                tag = str(entry.get("tagName") or "")
                if entry.get("isPrerelease") is True and entry.get("isDraft") is not True and is_nightly_tag(tag, prefix):
                    items.append(entry)

    # Fallback: if legacy '<prefix>' was pushed past the top 100 releases, probe it directly.
    if not items:
        legacy = run_cmd(
            [
                "gh",
                "release",
                "view",
                prefix,
                "--repo",
                repo,
                "--json",
                "tagName,isPrerelease,isDraft,publishedAt,createdAt",
            ],
            check=False,
        )
        if legacy.returncode == 0 and legacy.stdout.strip():
            entry = json.loads(legacy.stdout)
            if isinstance(entry, dict) and entry.get("isPrerelease") is True and entry.get("isDraft") is not True:
                items.append(entry)

    items.sort(
        key=lambda e: (
            str(e.get("publishedAt") or e.get("createdAt") or ""),
            1 if str(e.get("tagName") or "").startswith(f"{prefix}-") else 0,
            str(e.get("tagName") or ""),
        ),
        reverse=True,
    )
    return items


def query_existing_release(repo: str, tag: str) -> tuple[bool, set[str], str]:
    res = run_cmd(
        ["gh", "release", "view", tag, "--repo", repo, "--json", "tagName,body,assets"],
        check=False,
    )
    if res.returncode != 0:
        return False, set(), ""
    data = json.loads(res.stdout)
    assets = {str(a["name"]) for a in (data.get("assets") or []) if a.get("name")}
    body = str(data.get("body") or "")
    return True, assets, body


def download_existing_sums(repo: str, tag: str, tmp_dir: Path) -> dict[str, str]:
    res = run_cmd(
        [
            "gh",
            "release",
            "download",
            tag,
            "--repo",
            repo,
            "--pattern",
            "SHA256SUMS.txt",
            "--dir",
            str(tmp_dir),
            "--clobber",
        ],
        check=False,
    )
    sums_path = tmp_dir / "SHA256SUMS.txt"
    if res.returncode == 0 and sums_path.is_file():
        return parse_sha256sums(sums_path.read_text(encoding="utf-8"))
    return {}


def download_release_assets(repo: str, tag: str, asset_names: list[str], dest_dir: Path) -> None:
    if not asset_names:
        return
    dest_dir.mkdir(parents=True, exist_ok=True)
    cmd = [
        "gh",
        "release",
        "download",
        tag,
        "--repo",
        repo,
        "--dir",
        str(dest_dir),
        "--clobber",
    ]
    for name in asset_names:
        cmd.extend(["--pattern", name])
    run_cmd(cmd)
    missing = [name for name in asset_names if not (dest_dir / name).is_file()]
    if missing:
        raise RuntimeError(f"Failed to download preserved asset(s) from '{tag}': {missing}")


def choose_immutable_tag(
    *,
    repo_root: Path,
    tag_prefix: str,
    build_date: str,
    short_sha: str,
    run_number: str,
    known_used_tags: set[str],
    check_remote: bool,
) -> str:
    prefix = tag_prefix.strip().rstrip("-") or "nightly"
    local_tags: set[str] = set()
    res = run_cmd(
        ["git", "-C", str(repo_root), "-c", f"safe.directory={repo_root}", "tag", "--list", f"{prefix}-*"],
        check=False,
    )
    if res.returncode == 0:
        local_tags = {line.strip() for line in res.stdout.splitlines() if line.strip()}

    taken = local_tags | known_used_tags

    def is_available(candidate: str) -> bool:
        if candidate in taken:
            return False
        if check_remote:
            rem = run_cmd(
                [
                    "git",
                    "-C",
                    str(repo_root),
                    "-c",
                    f"safe.directory={repo_root}",
                    "ls-remote",
                    "--tags",
                    "origin",
                    f"refs/tags/{candidate}",
                ],
                check=False,
            )
            if rem.returncode == 0 and rem.stdout.strip():
                return False
        return True

    base = f"{prefix}-{build_date}-{short_sha}"
    if is_available(base):
        return base

    run_num = run_number.strip()
    if run_num:
        with_run = f"{base}-r{run_num}"
        if is_available(with_run):
            return with_run
        idx = 2
        while True:
            cand = f"{with_run}-{idx}"
            if is_available(cand):
                return cand
            idx += 1

    idx = 2
    while True:
        cand = f"{base}-{idx}"
        if is_available(cand):
            return cand
        idx += 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Publish a new immutable-tag Nightly Pre-release with incremental asset carryover."
    )
    parser.add_argument("--repo", required=True, help="GitHub owner/repo")
    parser.add_argument("--sha", required=True, help="Full Git commit SHA being published")
    parser.add_argument(
        "--tag-prefix",
        default="nightly",
        help="Prefix for immutable dated pre-release tags (default: nightly -> nightly-YYYYMMDD-<short_sha>)",
    )
    parser.add_argument("--tag", default="", help="Deprecated alias for --tag-prefix")
    parser.add_argument("--run-number", default="", help="Optional CI run number for same-day same-SHA tie-breaking")
    parser.add_argument(
        "--retain-count",
        type=int,
        default=1,
        help="Number of latest Nightly Pre-releases to keep after publishing (default: 1; 0 = keep all dated releases)",
    )
    parser.add_argument("--build-date", required=True, help="Build date YYYYMMDD (UTC+8)")
    parser.add_argument("--build-timestamp", required=True, help="Build timestamp ISO8601 UTC")
    parser.add_argument("--version-name", required=True, help="Version base string from VERSION")
    parser.add_argument("--reason", default="changed-files", help="Trigger reason label")
    parser.add_argument("--base-sha", default="", help="Previous baseline commit SHA")
    parser.add_argument("--staged-devices-dir", default="", help="Directory with downloaded pabl-fb-* artifacts")
    parser.add_argument("--staged-ota-dir", default="", help="Directory with downloaded pabl-ota-module artifact")
    parser.add_argument("--repo-root", default=str(ROOT), help="Repository root path")
    parser.add_argument("--dry-run", action="store_true", help="Compute plan and render notes without calling GitHub/Git push")
    parser.add_argument("--notes-out", default="", help="Optional path to write rendered release notes")
    args = parser.parse_args(argv)

    repo_root = Path(args.repo_root).resolve()
    prefix = (args.tag_prefix.strip() or args.tag.strip() or "nightly").rstrip("-")
    short_sha = args.sha[:7]
    staged_devices_dir = Path(args.staged_devices_dir) if args.staged_devices_dir.strip() else None
    staged_ota_dir = Path(args.staged_ota_dir) if args.staged_ota_dir.strip() else None

    rebuilt_devices = collect_staged_devices(staged_devices_dir)
    rebuilt_ota_path: Path | None = None
    if staged_ota_dir and (staged_ota_dir / "pabl_ota_bridge.zip").is_file():
        rebuilt_ota_path = staged_ota_dir / "pabl_ota_bridge.zip"

    if not rebuilt_devices and rebuilt_ota_path is None:
        print("Nothing staged to publish for Nightly; exiting cleanly.")
        return 0

    active_product_tags = {
        device_config.load_device_spec(spec)["product_tag"]
        for spec in device_config.list_device_specs()
    }

    commit_subj_res = run_cmd(
        ["git", "-C", str(repo_root), "-c", f"safe.directory={repo_root}", "log", "-1", "--format=%s", args.sha],
        check=False,
    )
    commit_subject = commit_subj_res.stdout.strip() if commit_subj_res.returncode == 0 else ""

    with tempfile.TemporaryDirectory(prefix="pabl_nightly_pub_") as tmp_str:
        tmp_dir = Path(tmp_str)
        prior_releases: list[dict[str, Any]] = []
        prev_release_tag = ""
        existing_assets: set[str] = set()
        existing_body = ""
        existing_sums: dict[str, str] = {}

        if not args.dry_run:
            prior_releases = list_nightly_releases(args.repo, prefix)
            if prior_releases:
                prev_release_tag = str(prior_releases[0].get("tagName") or "")
                _, existing_assets, existing_body = query_existing_release(args.repo, prev_release_tag)
                if "SHA256SUMS.txt" in existing_assets:
                    existing_sums = download_existing_sums(args.repo, prev_release_tag, tmp_dir / "existing")

        existing_state = extract_state_from_body(existing_body)

        # Include gpt_tool.py whenever firmware was rebuilt or the previous release did not have it.
        rebuilt_gpt_path: Path | None = None
        if rebuilt_devices or "gpt_tool.py" not in existing_assets:
            for dev in rebuilt_devices.values():
                if dev.get("gpt_tool_path"):
                    rebuilt_gpt_path = dev["gpt_tool_path"]
                    break
            if rebuilt_gpt_path is None:
                fallback_gpt = repo_root / "scripts" / "gpt_tool.py"
                if fallback_gpt.is_file():
                    rebuilt_gpt_path = fallback_gpt

        next_state, stale_assets, preserved_assets, merged_sums, upload_list = compute_asset_plan(
            existing_assets=existing_assets,
            existing_state=existing_state,
            existing_sums=existing_sums,
            active_product_tags=active_product_tags,
            rebuilt_devices=rebuilt_devices,
            rebuilt_ota_path=rebuilt_ota_path,
            rebuilt_gpt_tool_path=rebuilt_gpt_path,
            build_date=args.build_date,
            build_timestamp=args.build_timestamp,
            head_sha=args.sha,
            version_name=args.version_name,
        )

        # Determine a strictly unused, immutable tag name.
        known_used_tags: set[str] = {
            str(r.get("tagName") or "") for r in prior_releases if r.get("tagName")
        }
        prev_used = existing_state.get("used_tags")
        if isinstance(prev_used, list):
            known_used_tags.update(str(t) for t in prev_used if isinstance(t, str) and t)
        if isinstance(existing_state.get("tag"), str) and existing_state["tag"]:
            known_used_tags.add(existing_state["tag"])

        new_tag = choose_immutable_tag(
            repo_root=repo_root,
            tag_prefix=prefix,
            build_date=args.build_date,
            short_sha=short_sha,
            run_number=args.run_number,
            known_used_tags=known_used_tags,
            check_remote=not args.dry_run,
        )

        # Stage newly built files into a clean upload directory so asset basenames are exact.
        stage_dir = tmp_dir / "upload"
        stage_dir.mkdir(parents=True, exist_ok=True)
        staged_files: list[Path] = []
        for src in upload_list:
            dst = stage_dir / src.name
            shutil.copy2(src, dst)
            staged_files.append(dst)

        # Carry forward untouched assets from the previous Nightly Pre-release into the new one.
        if prev_release_tag and preserved_assets and not args.dry_run:
            preserved_dir = tmp_dir / "preserved"
            download_release_assets(args.repo, prev_release_tag, preserved_assets, preserved_dir)
            for name in preserved_assets:
                src = preserved_dir / name
                actual_sha = sha256_file(src)
                expected_sha = merged_sums.get(name, "")
                if expected_sha and expected_sha != actual_sha:
                    raise RuntimeError(
                        f"SHA-256 mismatch for preserved asset '{name}' from '{prev_release_tag}': "
                        f"expected {expected_sha}, got {actual_sha}"
                    )
                if not expected_sha:
                    merged_sums[name] = actual_sha
                dst = stage_dir / name
                shutil.copy2(src, dst)
                staged_files.append(dst)

        staged_files.sort(key=lambda p: p.name)

        # Keep bounded same-day tag history in state so deleted same-day tags are never recreated.
        today_prefix = f"{prefix}-{args.build_date}-"
        recent_used = sorted(
            {t for t in known_used_tags if t.startswith(today_prefix)} | {new_tag}
        )[-20:]
        next_state["tag"] = new_tag
        next_state["used_tags"] = recent_used

        sums_path = stage_dir / "SHA256SUMS.txt"
        sums_path.write_bytes(format_sha256sums(merged_sums).encode("utf-8"))

        notes_text = render_nightly_notes(
            state=next_state,
            merged_sums=merged_sums,
            rebuilt_device_specs=set(rebuilt_devices.keys()),
            rebuilt_ota=rebuilt_ota_path is not None,
            reason=args.reason,
            base_sha=args.base_sha.strip(),
            head_sha=args.sha,
            commit_subject=commit_subject,
            build_date=args.build_date,
            build_timestamp=args.build_timestamp,
            version_name=args.version_name,
            repo=args.repo,
            tag_name=new_tag,
        )
        notes_path = tmp_dir / "nightly_notes.md"
        notes_path.write_bytes(notes_text.encode("utf-8"))
        if args.notes_out:
            Path(args.notes_out).write_bytes(notes_text.encode("utf-8"))

        print(f"Previous Nightly release: {prev_release_tag or '<none>'}")
        print(f"New immutable Nightly tag: {new_tag}")
        print(f"Newly rebuilt files ({len(upload_list)}): {[p.name for p in upload_list]}")
        print(f"Preserved carryover assets ({len(preserved_assets)}): {preserved_assets}")
        print(f"Superseded/dropped assets ({len(stale_assets)}): {stale_assets}")

        if args.dry_run:
            print("[dry-run] Skipping Git tag push, GitHub Release creation, and old release pruning.")
            return 0

        title = f"Nightly ({args.build_date})"

        # 1. Push brand-new immutable annotated tag (never force-push).
        run_cmd(["git", "-C", str(repo_root), "config", "user.name", "github-actions[bot]"])
        run_cmd(
            [
                "git",
                "-C",
                str(repo_root),
                "config",
                "user.email",
                "41898282+github-actions[bot]@users.noreply.github.com",
            ]
        )
        run_cmd(
            [
                "git",
                "-C",
                str(repo_root),
                "tag",
                "-a",
                new_tag,
                "-m",
                f"Nightly build {args.build_date} ({short_sha})",
                args.sha,
            ]
        )
        run_cmd(["git", "-C", str(repo_root), "push", "origin", f"refs/tags/{new_tag}"])

        # 2. Create brand-new GitHub Pre-release so publishedAt always matches the actual publish time.
        try:
            run_cmd(
                [
                    "gh",
                    "release",
                    "create",
                    new_tag,
                    "--repo",
                    args.repo,
                    "--prerelease",
                    "--target",
                    args.sha,
                    "--title",
                    title,
                    "--notes-file",
                    str(notes_path),
                    *[str(p) for p in staged_files],
                    str(sums_path),
                ]
            )
        except Exception:
            # Roll back partial release and unreferenced remote tag so the next run retries cleanly.
            run_cmd(["gh", "release", "delete", new_tag, "--repo", args.repo, "--yes"], check=False)
            run_cmd(["git", "-C", str(repo_root), "push", "origin", f":refs/tags/{new_tag}"], check=False)
            raise

        # 3. Prune superseded Nightly Pre-releases (and remote tags) only after the new release succeeded.
        retain_count = max(0, int(args.retain_count))
        prune_tags: list[str] = []
        if retain_count > 0:
            ordered_tags = [new_tag] + [
                str(r["tagName"]) for r in prior_releases if str(r.get("tagName") or "") != new_tag
            ]
            keep_set = set(ordered_tags[:retain_count])
            for old_tag in ordered_tags[retain_count:]:
                if old_tag != new_tag and old_tag not in prune_tags:
                    prune_tags.append(old_tag)
            # Always retire the legacy rolling tag (e.g. 'nightly') once replaced by an immutable tag.
            if prefix in keep_set and prefix != new_tag and prefix not in prune_tags:
                prune_tags.append(prefix)
        else:
            for r in prior_releases:
                old_tag = str(r.get("tagName") or "")
                if old_tag == prefix and old_tag != new_tag and old_tag not in prune_tags:
                    prune_tags.append(old_tag)

        for old_tag in prune_tags:
            print(f"Pruning superseded Nightly Pre-release and remote tag '{old_tag}'...")
            res = run_cmd(
                ["gh", "release", "delete", old_tag, "--repo", args.repo, "--yes", "--cleanup-tag"],
                check=False,
            )
            if res.returncode != 0:
                print(
                    f"WARN: Failed to delete superseded release '{old_tag}': {res.stderr.strip()}",
                    file=sys.stderr,
                )

        print(f"Successfully published Nightly Pre-release '{new_tag}' at {short_sha}.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
