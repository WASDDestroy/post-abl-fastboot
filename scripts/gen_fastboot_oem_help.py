#!/usr/bin/env python3
"""Generate the build-time Fastboot `oem help` command handler (FastbootOemHelpGen.h).

This script:
1. Parses FastbootCmds.c and OemPlatformLib*.c to discover every registered
   Fastboot command in the firmware.
2. Validates 1:1 coverage against src_overlay/Platforms/QcomModulePkg/Resources/fastboot_help.json
   so new commands cannot be added without help documentation (and stale entries fail fast).
3. Filters entries according to the target device profile's `oem_profile`
   (e.g. `supports_no_avb`, `library`, `has_rpmb_region`, `has_oemowninfo`).
4. Enforces strict printable ASCII and <= 60-byte Fastboot INFO payload bounds
   (so `"INFO" + line <= 64` bytes on every Fastboot host).
5. Emits a self-contained C header defining both the filtered help table and the
   complete `STATIC VOID CmdOemHelp (CONST CHAR8 *Arg, VOID *Data, UINT32 Size)` handler.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Optional

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from device_config import list_device_specs, load_device_spec  # noqa: E402

DEFAULT_SPEC_PATH = (
    ROOT / "src_overlay/Platforms/QcomModulePkg/Resources/fastboot_help.json"
)
DEFAULT_FASTBOOT_CMDS_PATH = (
    ROOT / "src_overlay/Platforms/QcomModulePkg/Library/FastbootLib/FastbootCmds.c"
)
DEFAULT_OEM_DIR_PATH = (
    ROOT / "src_overlay/Platforms/QcomModulePkg/Library/OemPlatformLib"
)

# Fastboot protocol INFO packet is "INFO" (4 bytes) + payload; keeping every line
# <= 60 bytes avoids truncation on legacy 64-byte Fastboot hosts and fits cleanly
# in 80-column terminals even with AOSP's 13-byte "(bootloader) " prefix.
MAX_INFO_PAYLOAD_BYTES = 60

CMD_LIST_ENTRY_RE = re.compile(
    r'\{\s*"([^"]*)"\s*,\s*(?:Cmd[A-Za-z0-9_]+|NULL)\s*\}'
)
FASTBOOT_REGISTER_RE = re.compile(
    r'\bFastbootRegister\s*\(\s*"([^"]+)"\s*,'
)
OEM_REGISTER_CMD_RE = re.compile(
    r'->\s*RegisterCmd\s*\(\s*"([^"]+)"\s*,'
)


def strip_c_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def discover_registered_commands(
    fastboot_cmds_path: Path,
    oem_dir_path: Path,
) -> set[str]:
    found: set[str] = set()

    fb_src = strip_c_comments(fastboot_cmds_path.read_text(encoding="utf-8"))
    m = re.search(
        r"struct\s+FastbootCmdDesc\s+cmd_list\s*\[\s*\]\s*=\s*\{(.*?)\};",
        fb_src,
        flags=re.S,
    )
    if not m:
        raise ValueError(
            f"Could not locate `struct FastbootCmdDesc cmd_list[]` in {fastboot_cmds_path}"
        )
    for name in CMD_LIST_ENTRY_RE.findall(m.group(1)):
        if name:
            found.add(name)
    for name in FASTBOOT_REGISTER_RE.findall(fb_src):
        if name:
            found.add(name)

    if not oem_dir_path.is_dir():
        raise FileNotFoundError(f"OemPlatformLib directory not found: {oem_dir_path}")
    for c_file in sorted(oem_dir_path.glob("OemPlatformLib*.c")):
        oem_src = strip_c_comments(c_file.read_text(encoding="utf-8"))
        for name in OEM_REGISTER_CMD_RE.findall(oem_src):
            if name:
                found.add(name)

    if not found:
        raise ValueError("Discovered zero registered Fastboot commands")
    return found


def validate_ascii_line(label: str, line: str) -> None:
    if not line:
        raise ValueError(f"{label}: line must not be empty")
    for ch in line:
        code = ord(ch)
        if code < 0x20 or code > 0x7E:
            raise ValueError(
                f"{label}: non-printable or non-ASCII char {ch!r} (U+{code:04X}) in {line!r}"
            )
    if len(line) > MAX_INFO_PAYLOAD_BYTES:
        raise ValueError(
            f"{label}: length {len(line)} exceeds {MAX_INFO_PAYLOAD_BYTES}-byte Fastboot INFO limit: {line!r}"
        )


def c_escape(text: str) -> str:
    return text.replace("\\", "\\\\").replace('"', '\\"')


def load_and_validate_spec(
    spec_path: Path,
    discovered_cmds: set[str],
) -> tuple[list[dict], list[dict]]:
    spec = json.loads(spec_path.read_text(encoding="utf-8"))
    categories = spec.get("categories")
    entries = spec.get("entries")
    if not isinstance(categories, list) or not categories:
        raise ValueError(f"{spec_path}: missing non-empty 'categories' list")
    if not isinstance(entries, list) or not entries:
        raise ValueError(f"{spec_path}: missing non-empty 'entries' list")

    cat_map: dict[str, dict] = {}
    for idx, cat in enumerate(categories):
        key = cat.get("key")
        title = cat.get("title")
        if not isinstance(key, str) or not re.match(r"^[a-z][a-z0-9_-]*$", key):
            raise ValueError(f"{spec_path}: categories[{idx}].key invalid: {key!r}")
        if key in cat_map:
            raise ValueError(f"{spec_path}: duplicate category key {key!r}")
        if not isinstance(title, str) or not title:
            raise ValueError(f"{spec_path}: categories[{idx}].title invalid")
        validate_ascii_line(f"category[{key}] banner", f"[{title}]")
        cat_map[key] = cat

    protocol_internal = set(spec.get("protocol_internal") or [])
    conditional_ignored = set(spec.get("conditional_ignored") or [])

    documented_cmds: set[str] = set()
    seen_usages: set[str] = set()
    for idx, entry in enumerate(entries):
        cat_key = entry.get("category")
        if cat_key not in cat_map:
            raise ValueError(
                f"{spec_path}: entries[{idx}].category {cat_key!r} not in categories"
            )
        usage = entry.get("usage")
        desc = entry.get("desc")
        if not isinstance(usage, str) or not isinstance(desc, str):
            raise ValueError(f"{spec_path}: entries[{idx}] missing string usage/desc")
        if usage in seen_usages:
            raise ValueError(f"{spec_path}: duplicate usage {usage!r}")
        seen_usages.add(usage)

        validate_ascii_line(f"entries[{idx}] usage", usage)
        validate_ascii_line(f"entries[{idx}] desc", f"  {desc}")

        reg_cmds = entry.get("registered_cmds")
        if not isinstance(reg_cmds, list):
            raise ValueError(
                f"{spec_path}: entries[{idx}].registered_cmds must be a list"
            )
        for cmd in reg_cmds:
            if not isinstance(cmd, str) or not cmd:
                raise ValueError(
                    f"{spec_path}: entries[{idx}].registered_cmds has invalid item {cmd!r}"
                )
            documented_cmds.add(cmd)

    accounted = documented_cmds | protocol_internal | conditional_ignored
    missing_from_spec = sorted(discovered_cmds - accounted)
    if missing_from_spec:
        raise ValueError(
            "Registered Fastboot commands missing from fastboot_help.json: "
            + ", ".join(missing_from_spec)
        )

    stale_in_spec = sorted(accounted - discovered_cmds)
    if stale_in_spec:
        raise ValueError(
            "Commands in fastboot_help.json not registered in C source: "
            + ", ".join(stale_in_spec)
        )

    return categories, entries


def entry_active_for_device(entry: dict, cfg: dict) -> bool:
    oem = cfg.get("oem_profile") or {}
    supports_no_avb = bool(oem.get("supports_no_avb", True))
    oem_lib = str(oem.get("library") or "null")

    if entry.get("require_no_avb") and not supports_no_avb:
        return False
    req_lib = entry.get("require_oem_library")
    if req_lib and oem_lib != req_lib:
        return False
    req_flag = entry.get("require_oem_flag")
    if req_flag and not bool(oem.get(req_flag, False)):
        return False
    return True


def render_header(
    cfg: dict,
    categories: list[dict],
    entries: list[dict],
) -> tuple[str, dict]:
    cat_map = {c["key"]: c for c in categories}
    cat_order = {c["key"]: idx for idx, c in enumerate(categories)}

    active_entries = [e for e in entries if entry_active_for_device(e, cfg)]
    active_entries.sort(key=lambda e: cat_order[e["category"]])

    active_cat_keys: list[str] = []
    for c in categories:
        if any(e["category"] == c["key"] for e in active_entries):
            active_cat_keys.append(c["key"])

    topics_line = "Topics: " + " ".join(active_cat_keys + ["oem", "all"])
    validate_ascii_line("topics_line", topics_line)
    search_line = "Search: oem help <topic|word> (e.g. oem, wdog, gpt)"
    validate_ascii_line("search_line", search_line)

    product_tag = str(cfg.get("product_tag") or cfg.get("device") or "PABL")
    validate_ascii_line("product_tag", product_tag)

    default_count = sum(
        1 for e in active_entries if cat_map[e["category"]].get("default_visible", True)
    )
    declined_count = sum(1 for e in active_entries if e.get("declined_allowed", False))

    lines: list[str] = [
        "/* Auto-generated by scripts/gen_fastboot_oem_help.py - DO NOT EDIT BY HAND */",
        f"/* Target device: {cfg['soc']}/{cfg['device']} ({product_tag}) */",
        "#ifndef __FASTBOOT_OEM_HELP_GEN_H__",
        "#define __FASTBOOT_OEM_HELP_GEN_H__",
        "",
        f'#define PABL_HELP_DEVICE_TAG       "{c_escape(product_tag)}"',
        f"#define PABL_HELP_MAX_LINE_LEN     {MAX_INFO_PAYLOAD_BYTES}U",
        "#define PABL_HELP_FLAG_DEFAULT     0x01U",
        "#define PABL_HELP_FLAG_DECLINED_OK 0x02U",
        "#define PABL_HELP_FLAG_OEM_CMD     0x04U",
        "",
        "typedef struct {",
        "  CONST CHAR8 *CategoryKey;",
        "  CONST CHAR8 *CategoryBanner;",
        "  CONST CHAR8 *Usage;",
        "  CONST CHAR8 *DescLine;",
        "  UINT8        Flags;",
        "} PABL_FASTBOOT_HELP_ENTRY;",
        "",
        "STATIC CONST PABL_FASTBOOT_HELP_ENTRY mPablFastbootHelpTable[] = {",
    ]

    for e in active_entries:
        cat = cat_map[e["category"]]
        flags: list[str] = []
        if cat.get("default_visible", True):
            flags.append("PABL_HELP_FLAG_DEFAULT")
        if e.get("declined_allowed", False):
            flags.append("PABL_HELP_FLAG_DECLINED_OK")
        if e["usage"].startswith("oem ") or " oem " in e["usage"]:
            flags.append("PABL_HELP_FLAG_OEM_CMD")
        flag_expr = " | ".join(flags) if flags else "0U"
        lines.extend(
            [
                "  {",
                f'    "{c_escape(cat["key"])}",',
                f'    "[{c_escape(cat["title"])}]",',
                f'    "{c_escape(e["usage"])}",',
                f'    "  {c_escape(e["desc"])}",',
                f"    {flag_expr},",
                "  },",
            ]
        )

    lines.extend(
        [
            "};",
            "",
            f'#define PABL_HELP_TOPICS_LINE "{c_escape(topics_line)}"',
            f'#define PABL_HELP_SEARCH_LINE "{c_escape(search_line)}"',
            "",
            "STATIC CHAR8",
            "PablHelpAsciiToLower (IN CHAR8 Ch)",
            "{",
            "  if ((Ch >= 'A') && (Ch <= 'Z')) {",
            "    return (CHAR8)(Ch - 'A' + 'a');",
            "  }",
            "  return Ch;",
            "}",
            "",
            "STATIC BOOLEAN",
            "PablHelpAsciiContainsI (",
            "  IN CONST CHAR8 *Haystack,",
            "  IN CONST CHAR8 *Needle",
            "  )",
            "{",
            "  UINTN NeedleLen;",
            "  UINTN Idx;",
            "",
            "  if ((Haystack == NULL) || (Needle == NULL)) {",
            "    return FALSE;",
            "  }",
            "  NeedleLen = AsciiStrLen (Needle);",
            "  if (NeedleLen == 0U) {",
            "    return TRUE;",
            "  }",
            "  while (*Haystack != '\\0') {",
            "    for (Idx = 0U; Idx < NeedleLen; Idx++) {",
            "      if (Haystack[Idx] == '\\0') {",
            "        return FALSE;",
            "      }",
            "      if (PablHelpAsciiToLower (Haystack[Idx]) !=",
            "          PablHelpAsciiToLower (Needle[Idx])) {",
            "        break;",
            "      }",
            "    }",
            "    if (Idx == NeedleLen) {",
            "      return TRUE;",
            "    }",
            "    Haystack++;",
            "  }",
            "  return FALSE;",
            "}",
            "",
            "STATIC BOOLEAN",
            "PablHelpIsKnownCategory (IN CONST CHAR8 *Key)",
            "{",
            "  UINTN Idx;",
            "  for (Idx = 0U; Idx < ARRAY_SIZE (mPablFastbootHelpTable); Idx++) {",
            "    if (AsciiStriCmp (mPablFastbootHelpTable[Idx].CategoryKey, Key) == 0) {",
            "      return TRUE;",
            "    }",
            "  }",
            "  return FALSE;",
            "}",
            "",
            "STATIC VOID",
            "PablHelpEmitWrappedField (",
            "  IN CONST CHAR8 *Prefix,",
            "  IN CONST CHAR8 *Value",
            "  )",
            "{",
            "  CHAR8        Line[PABL_HELP_MAX_LINE_LEN + 1U];",
            "  UINTN        PrefixLen;",
            "  UINTN        MaxValLen;",
            "  CONST CHAR8 *Cursor;",
            "",
            "  if ((Prefix == NULL) || (Value == NULL)) {",
            "    return;",
            "  }",
            "  PrefixLen = AsciiStrLen (Prefix);",
            "  if (PrefixLen >= PABL_HELP_MAX_LINE_LEN) {",
            "    return;",
            "  }",
            "  MaxValLen = PABL_HELP_MAX_LINE_LEN - PrefixLen;",
            "  Cursor = Value;",
            "  while (*Cursor != '\\0') {",
            "    UINTN Remain = AsciiStrLen (Cursor);",
            "    UINTN Chunk = (Remain > MaxValLen) ? MaxValLen : Remain;",
            "    CopyMem (Line, Prefix, PrefixLen);",
            "    CopyMem (Line + PrefixLen, Cursor, Chunk);",
            "    Line[PrefixLen + Chunk] = '\\0';",
            "    SendFastbootInfoLine (Line);",
            "    Cursor += Chunk;",
            "    Prefix = \"  \";",
            "    PrefixLen = 2U;",
            "    MaxValLen = PABL_HELP_MAX_LINE_LEN - PrefixLen;",
            "  }",
            "}",
            "",
            "/* Auto-generated Fastboot `oem help` command handler. */",
            "STATIC VOID",
            "CmdOemHelp (CONST CHAR8 *Arg, VOID *Data, UINT32 Size)",
            "{",
            "  CHAR8        ArgBuf[48];",
            "  CHAR8        Line[PABL_HELP_MAX_LINE_LEN + 1U];",
            "  CONST CHAR8 *Filter;",
            "  BOOLEAN      DeclinedMode;",
            "  BOOLEAN      ShowAll = FALSE;",
            "  BOOLEAN      OnlyOem = FALSE;",
            "  BOOLEAN      MatchCategory = FALSE;",
            "  CONST CHAR8 *LastBanner = NULL;",
            "  UINTN        Idx;",
            "  UINTN        Matched = 0U;",
            "",
            "  (VOID)Data;",
            "  (VOID)Size;",
            "",
            "  if ((Arg != NULL) && (Arg[0] != '\\0') && (Arg[0] != ' ')) {",
            '    FastbootFail ("Unknown command");',
            "    return;",
            "  }",
            "",
            "  Filter = OemArgTrim (Arg, ArgBuf, sizeof (ArgBuf));",
            "  DeclinedMode = IsLicenseTermsDeclined ();",
            "",
            "  if (DeclinedMode) {",
            "    CONST CHAR8 *RestoreTargets;",
            "    AsciiSPrint (Line, sizeof (Line),",
            '                 "=== PABL-FB %a (%a) Stock Restore ===",',
            "                 PABL_FB_VERSION_NAME, PABL_HELP_DEVICE_TAG);",
            "    SendFastbootInfoLine (Line);",
            '    SendFastbootInfoLine ("Terms declined: stock restore commands only.");',
            "    RestoreTargets = (CONST CHAR8 *)FixedPcdGetPtr (PcdPablDeclinedRestoreTargets);",
            '    if ((RestoreTargets == NULL) || (RestoreTargets[0] == \'\\0\')) {',
            '      RestoreTargets = "raw_boot,abl,xbl,partition:4";',
            "    }",
            '    PablHelpEmitWrappedField ("Allowed flash: ", RestoreTargets);',
            "    for (Idx = 0U; Idx < ARRAY_SIZE (mPablFastbootHelpTable); Idx++) {",
            "      CONST PABL_FASTBOOT_HELP_ENTRY *Entry = &mPablFastbootHelpTable[Idx];",
            "      if ((Entry->Flags & PABL_HELP_FLAG_DECLINED_OK) == 0U) {",
            "        continue;",
            "      }",
            "      if ((*Filter != '\\0') &&",
            '          (AsciiStriCmp (Filter, "all") != 0) &&',
            "          !PablHelpAsciiContainsI (Entry->Usage, Filter) &&",
            "          !PablHelpAsciiContainsI (Entry->DescLine, Filter)) {",
            "        continue;",
            "      }",
            "      SendFastbootInfoLine (Entry->Usage);",
            "      SendFastbootInfoLine (Entry->DescLine);",
            "      Matched++;",
            "    }",
            "    if ((Matched == 0U) && (*Filter != '\\0')) {",
            '      FastbootFail ("No stock-restore help match; run \'oem help\'");',
            "      return;",
            "    }",
            '    FastbootOkay ("");',
            "    return;",
            "  }",
            "",
            "  if (*Filter != '\\0') {",
            '    if (AsciiStriCmp (Filter, "all") == 0) {',
            "      ShowAll = TRUE;",
            '    } else if (AsciiStriCmp (Filter, "oem") == 0) {',
            "      OnlyOem = TRUE;",
            "    } else if (PablHelpIsKnownCategory (Filter)) {",
            "      MatchCategory = TRUE;",
            "    }",
            "  }",
            "",
            "  for (Idx = 0U; Idx < ARRAY_SIZE (mPablFastbootHelpTable); Idx++) {",
            "    CONST PABL_FASTBOOT_HELP_ENTRY *Entry = &mPablFastbootHelpTable[Idx];",
            "    BOOLEAN Include = FALSE;",
            "",
            "    if (*Filter == '\\0') {",
            "      Include = ((Entry->Flags & PABL_HELP_FLAG_DEFAULT) != 0U);",
            "    } else if (ShowAll) {",
            "      Include = TRUE;",
            "    } else if (OnlyOem) {",
            "      Include = ((Entry->Flags & PABL_HELP_FLAG_OEM_CMD) != 0U);",
            "    } else if (MatchCategory) {",
            "      Include = (AsciiStriCmp (Entry->CategoryKey, Filter) == 0);",
            "    } else {",
            "      Include = PablHelpAsciiContainsI (Entry->Usage, Filter) ||",
            "                PablHelpAsciiContainsI (Entry->DescLine, Filter) ||",
            "                PablHelpAsciiContainsI (Entry->CategoryBanner, Filter);",
            "    }",
            "",
            "    if (!Include) {",
            "      continue;",
            "    }",
            "",
            "    if (Matched == 0U) {",
            "      AsciiSPrint (Line, sizeof (Line),",
            '                   "=== PABL-FB %a (%a) Help ===",',
            "                   PABL_FB_VERSION_NAME, PABL_HELP_DEVICE_TAG);",
            "      SendFastbootInfoLine (Line);",
            "    }",
            "",
            "    if ((LastBanner == NULL) ||",
            "        (AsciiStrCmp (LastBanner, Entry->CategoryBanner) != 0)) {",
            "      SendFastbootInfoLine (Entry->CategoryBanner);",
            "      LastBanner = Entry->CategoryBanner;",
            "    }",
            "    SendFastbootInfoLine (Entry->Usage);",
            "    SendFastbootInfoLine (Entry->DescLine);",
            "    Matched++;",
            "  }",
            "",
            "  if (Matched == 0U) {",
            '    FastbootFail ("No matching help; try \'oem help\' or \'oem help all\'");',
            "    return;",
            "  }",
            "",
            "  if (*Filter == '\\0') {",
            '    SendFastbootInfoLine ("---");',
            "    SendFastbootInfoLine (PABL_HELP_TOPICS_LINE);",
            "    SendFastbootInfoLine (PABL_HELP_SEARCH_LINE);",
            "  }",
            "",
            '  FastbootOkay ("");',
            "}",
            "",
            "#endif /* __FASTBOOT_OEM_HELP_GEN_H__ */",
            "",
        ]
    )

    stats = {
        "device": f"{cfg['soc']}/{cfg['device']}",
        "product_tag": product_tag,
        "total_entries": len(active_entries),
        "default_entries": default_count,
        "declined_entries": declined_count,
        "categories": active_cat_keys,
        "topics_line": topics_line,
    }
    return "\n".join(lines), stats


def run_self_test(
    spec_path: Path,
    fastboot_cmds_path: Path,
    oem_dir_path: Path,
) -> None:
    discovered = discover_registered_commands(fastboot_cmds_path, oem_dir_path)
    categories, entries = load_and_validate_spec(spec_path, discovered)

    specs = list_device_specs()
    assert specs, "No device specs found under config/devices"
    for spec_name in specs:
        cfg = load_device_spec(spec_name)
        hdr, stats = render_header(cfg, categories, entries)
        assert "CmdOemHelp (CONST CHAR8 *Arg, VOID *Data, UINT32 Size)" in hdr
        oem = cfg.get("oem_profile") or {}
        if oem.get("library") == "lenovo" and oem.get("has_rpmb_region"):
            assert "oem toggle-region <PRC|ROW>" in hdr
        else:
            assert "oem toggle-region <PRC|ROW>" not in hdr
        if oem.get("library") == "lenovo" and oem.get("has_oemowninfo"):
            assert "oem oemowninfo-get <field>" in hdr
        else:
            assert "oem oemowninfo-get <field>" not in hdr
        if not bool(oem.get("supports_no_avb", True)):
            assert "oem clearindex" not in hdr
            assert "oem rpmb-info [all]" not in hdr
            assert "oem noavb-orange [0|1]" not in hdr
        else:
            assert "oem clearindex" in hdr
            assert "oem rpmb-info [all]" in hdr
        print(
            f"  [OK] {stats['device']}: {stats['total_entries']} entries "
            f"({stats['default_entries']} default, {stats['declined_entries']} declined-ok, "
            f"cats={','.join(stats['categories'])})"
        )

    # Verify drift detection fails when a fake unregistered command is present
    try:
        load_and_validate_spec(spec_path, discovered | {"oem phantom-cmd"})
    except ValueError as exc:
        assert "oem phantom-cmd" in str(exc)
    else:
        raise AssertionError("Expected drift check failure for missing command")

    print(
        f"gen_fastboot_oem_help self-test PASSED "
        f"({len(discovered)} registered C commands verified across {len(specs)} devices)."
    )


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", default="", help="Device profile '<soc>/<device>'")
    parser.add_argument("--out", default="", help="Generated header output path")
    parser.add_argument("--spec", default=str(DEFAULT_SPEC_PATH), help="Path to fastboot_help.json")
    parser.add_argument(
        "--fastboot-cmds",
        default=str(DEFAULT_FASTBOOT_CMDS_PATH),
        help="Path to FastbootCmds.c",
    )
    parser.add_argument(
        "--oem-dir",
        default=str(DEFAULT_OEM_DIR_PATH),
        help="Path to OemPlatformLib directory",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Validate spec coverage and header generation across all device profiles",
    )
    args = parser.parse_args(argv)

    spec_path = Path(args.spec)
    fb_path = Path(args.fastboot_cmds)
    oem_dir = Path(args.oem_dir)

    if args.self_test:
        run_self_test(spec_path, fb_path, oem_dir)
        return 0

    if not args.device or not args.out:
        parser.error("Provide --device and --out (or --self-test)")

    try:
        discovered = discover_registered_commands(fb_path, oem_dir)
        categories, entries = load_and_validate_spec(spec_path, discovered)
        cfg = load_device_spec(args.device)
        hdr, stats = render_header(cfg, categories, entries)
    except (ValueError, FileNotFoundError) as exc:
        parser.error(str(exc))

    Path(args.out).write_text(hdr, encoding="ascii", newline="\n")
    print(
        f"FastbootOemHelpGen.h: {stats['device']}: "
        f"{stats['total_entries']} entries ({stats['default_entries']} default, "
        f"{len(discovered)} C cmds verified)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
