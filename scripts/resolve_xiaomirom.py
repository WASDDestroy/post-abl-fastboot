#!/usr/bin/env python3
"""Resolve a Xiaomi Recovery ROM (.zip) direct download URL from xiaomirom.com.

UNIX-style CLI contract:
- On success: prints exactly one URL to stdout and exits with code 0.
- On failure: prints nothing to stdout, writes diagnostics to stderr, and exits
  with a specific non-zero code:
    2 - Invalid arguments or ROM version format
    3 - Device ROM page not found on xiaomirom.com
    4 - Target ROM version not found or ambiguous
    5 - Download page found, but no preferred mirror URL matched
    6 - Network, HTTP, anti-bot challenge, or HEAD check failure

ROM identity format:
  <a.b.c.d>.<7-char-ID>   (optional leading "OS" prefix is accepted and normalized)
Example:
  python3 scripts/resolve_xiaomirom.py --device <codename> --version 4.0.12.0.XPZCNXM
"""

from __future__ import annotations

import argparse
import os
import re
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

try:
    import device_config
except ImportError:  # pragma: no cover
    device_config = None  # type: ignore[assignment]

EXIT_OK = 0
EXIT_BAD_ARGS = 2
EXIT_DEVICE_NOT_FOUND = 3
EXIT_VERSION_NOT_FOUND = 4
EXIT_NO_PREFERRED_MIRROR = 5
EXIT_NETWORK_ERROR = 6

SITE_BASE = "https://xiaomirom.com"
SITEMAP_URL = f"{SITE_BASE}/en/sitemap.xml"
DEFAULT_TIMEOUT = 20.0
DEFAULT_CACHE_TTL_SEC = 24 * 3600
USER_AGENT = (
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
    "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
)

# ROM identity: a.b.c.d.<7 uppercase letters> (optional leading OS)
ROM_VERSION_RE = re.compile(r"^(?:OS)?(?P<core>\d+\.\d+\.\d+\.\d+\.[A-Z]{7})$")
CODENAME_RE = re.compile(r"^[a-z0-9_]+$")

# Region code mapping from chars [3:5] of the 7-char Xiaomi ROM ID
REGION_BY_CODE = {
    "CN": "china",
    "EU": "europe",
    "MI": "global",
    "IN": "india",
    "ID": "indonesia",
    "RU": "russia",
    "TR": "turkey",
    "TW": "taiwan",
    "JP": "japan",
    "KR": "korea",
}

CHALLENGE_MARKERS = (
    "cf-browser-verification",
    "__cf_chl_",
    "Just a moment...",
    "Checking your browser before accessing",
)

HREF_RE = re.compile(r'href=["\']([^"\']+)["\']', re.IGNORECASE)
URL_RE = re.compile(r'https://[^\s"\'<>]+', re.IGNORECASE)
LOC_RE = re.compile(r"<loc>([^<]+)</loc>", re.IGNORECASE)


class ResolveError(Exception):
    def __init__(self, message: str, exit_code: int) -> None:
        super().__init__(message)
        self.exit_code = exit_code


def log(msg: str) -> None:
    print(f"[resolve_xiaomirom] {msg}", file=sys.stderr)


def normalize_version(raw: str) -> str:
    text = raw.strip().upper()
    m = ROM_VERSION_RE.match(text)
    if not m:
        raise ResolveError(
            f"Invalid ROM version {raw!r}; expected '<a.b.c.d>.<7-char-ID>' "
            f"(optional leading 'OS', e.g. '1.0.2.0.ABCDEFG' or 'OS1.0.2.0.ABCDEFG').",
            EXIT_BAD_ARGS,
        )
    return "OS" + m.group("core")


def region_from_version(norm_version: str) -> str | None:
    # norm_version is "OS<a.b.c.d>.<7 chars>"
    rom_id = norm_version.rsplit(".", 1)[1]
    return REGION_BY_CODE.get(rom_id[3:5])


def resolve_device_and_default_version(device_arg: str) -> tuple[str, str | None]:
    raw = device_arg.strip()
    if not raw:
        raise ResolveError("Empty --device value.", EXIT_BAD_ARGS)

    # Allow '<soc>/<device>' profile specs via device_config
    if "/" in raw:
        if device_config is None:
            raise ResolveError(
                f"Cannot load device spec {raw!r}: device_config.py unavailable.",
                EXIT_BAD_ARGS,
            )
        try:
            cfg = device_config.load_device_spec(raw)
        except Exception as exc:
            raise ResolveError(f"Failed to load device spec {raw!r}: {exc}", EXIT_BAD_ARGS) from exc

        codename = ""
        for alias in cfg.get("aliases") or []:
            cand = str(alias).strip().lower()
            if CODENAME_RE.match(cand) and not cand.startswith("xiaomi-"):
                codename = cand
                break
        if not codename:
            dev = str(cfg.get("device") or "").strip().lower()
            if "-" in dev:
                dev = dev.rsplit("-", 1)[1]
            codename = dev

        baseline = None
        ext = cfg.get("firmware_extract")
        if isinstance(ext, dict) and ext.get("baseline_version"):
            baseline = str(ext["baseline_version"]).strip()
        if not CODENAME_RE.match(codename):
            raise ResolveError(
                f"Could not derive a valid codename from device spec {raw!r} (got {codename!r}).",
                EXIT_BAD_ARGS,
            )
        return codename, baseline

    codename = raw.lower()
    if not CODENAME_RE.match(codename):
        raise ResolveError(
            f"Invalid device codename {raw!r}; expected lowercase letters/digits/underscore "
            f"or a '<soc>/<device>' spec.",
            EXIT_BAD_ARGS,
        )
    return codename, None


def build_opener(*, proxy: str, no_proxy: bool) -> urllib.request.OpenerDirector:
    if no_proxy:
        return urllib.request.build_opener(urllib.request.ProxyHandler({}))
    if proxy:
        return urllib.request.build_opener(
            urllib.request.ProxyHandler({"http": proxy, "https": proxy})
        )
    return urllib.request.build_opener()


def http_get_text(
    opener: urllib.request.OpenerDirector,
    url: str,
    *,
    timeout: float,
) -> str:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    try:
        with opener.open(req, timeout=timeout) as resp:
            status = getattr(resp, "status", 200)
            if status != 200:
                raise ResolveError(f"HTTP {status} fetching {url}", EXIT_NETWORK_ERROR)
            body = resp.read().decode("utf-8", errors="replace")
    except ResolveError:
        raise
    except urllib.error.HTTPError as exc:
        raise ResolveError(f"HTTP {exc.code} fetching {url}: {exc.reason}", EXIT_NETWORK_ERROR) from exc
    except Exception as exc:
        raise ResolveError(f"Network error fetching {url}: {exc}", EXIT_NETWORK_ERROR) from exc

    for marker in CHALLENGE_MARKERS:
        if marker in body:
            raise ResolveError(
                f"Blocked by anti-bot challenge on {url} (marker: {marker!r}).",
                EXIT_NETWORK_ERROR,
            )
    return body


def http_head_check(
    opener: urllib.request.OpenerDirector,
    url: str,
    *,
    timeout: float,
) -> None:
    req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": USER_AGENT})
    try:
        with opener.open(req, timeout=timeout) as resp:
            status = getattr(resp, "status", 0)
            accept_ranges = str(resp.headers.get("Accept-Ranges") or "").lower()
            if status not in (200, 206):
                raise ResolveError(
                    f"HEAD check failed for {url}: HTTP {status}", EXIT_NETWORK_ERROR
                )
            if "bytes" not in accept_ranges:
                log(f"Warning: {url} returned Accept-Ranges={accept_ranges!r} (expected 'bytes')")
    except ResolveError:
        raise
    except urllib.error.HTTPError as exc:
        raise ResolveError(
            f"HEAD check failed for {url}: HTTP {exc.code} {exc.reason}", EXIT_NETWORK_ERROR
        ) from exc
    except Exception as exc:
        raise ResolveError(f"HEAD check error for {url}: {exc}", EXIT_NETWORK_ERROR) from exc


def get_cache_path() -> Path:
    xdg = os.environ.get("XDG_CACHE_HOME", "").strip()
    if xdg:
        return Path(xdg) / "pabl_xiaomirom" / "en_sitemap.xml"
    home = Path.home()
    if home and home.is_dir():
        return home / ".cache" / "pabl_xiaomirom" / "en_sitemap.xml"
    return Path(tempfile.gettempdir()) / "pabl_xiaomirom" / "en_sitemap.xml"


def load_sitemap(
    opener: urllib.request.OpenerDirector,
    *,
    timeout: float,
    use_cache: bool,
    cache_ttl: int,
) -> str:
    cache_path = get_cache_path()
    if use_cache and cache_path.is_file():
        age = time.time() - cache_path.stat().st_mtime
        if age <= cache_ttl:
            log(f"Using cached sitemap ({cache_path}, age {int(age)}s)")
            return cache_path.read_text(encoding="utf-8", errors="replace")

    log(f"Fetching sitemap {SITEMAP_URL}...")
    xml_text = http_get_text(opener, SITEMAP_URL, timeout=timeout)
    if use_cache:
        try:
            cache_path.parent.mkdir(parents=True, exist_ok=True)
            tmp = cache_path.with_suffix(".xml.tmp")
            tmp.write_text(xml_text, encoding="utf-8")
            tmp.replace(cache_path)
        except OSError as exc:
            log(f"Warning: could not write sitemap cache {cache_path}: {exc}")
    return xml_text


def find_download_urls_in_rom_page(
    html: str,
    codename: str,
    norm_version: str,
) -> list[str]:
    found: list[str] = []
    seen: set[str] = set()
    target_ver_low = norm_version.lower()
    code_token = f"-{codename}-"

    for href in HREF_RE.findall(html):
        if "/download/" not in href:
            continue
        full = urllib.parse.urljoin(SITE_BASE, href.split("#", 1)[0])
        full_low = full.lower()
        if code_token not in full_low:
            continue
        if target_ver_low not in full_low:
            continue
        # Ensure exact version boundary (avoid OS1.0.2.0 matching OS1.0.2.00)
        if not re.search(rf"-{re.escape(target_ver_low)}(?:[/-]|$)", full_low):
            continue
        if full not in seen:
            seen.add(full)
            found.append(full)
    return found


def find_download_page_url(
    opener: urllib.request.OpenerDirector,
    *,
    codename: str,
    norm_version: str,
    rom_slug: str,
    timeout: float,
    use_cache: bool,
    cache_ttl: int,
) -> str:
    # 1. Explicit --rom-slug skips sitemap completely
    if rom_slug:
        slug = rom_slug.strip().strip("/")
        rom_url = f"{SITE_BASE}/rom/{slug}/"
        log(f"Checking ROM page {rom_url}")
        html = http_get_text(opener, rom_url, timeout=timeout)
        dl_urls = find_download_urls_in_rom_page(html, codename, norm_version)
        if not dl_urls:
            raise ResolveError(
                f"Version {norm_version} not found for {codename} on {rom_url}.",
                EXIT_VERSION_NOT_FOUND,
            )
        if len(dl_urls) > 1:
            raise ResolveError(
                f"Ambiguous download pages for {codename} {norm_version}: {dl_urls}",
                EXIT_VERSION_NOT_FOUND,
            )
        return dl_urls[0]

    # 2. Locate via cached sitemap.xml
    xml_text = load_sitemap(opener, timeout=timeout, use_cache=use_cache, cache_ttl=cache_ttl)
    locs = LOC_RE.findall(xml_text)

    ver_re = re.compile(rf"-{re.escape(norm_version.lower())}(?:[/-]|$)")
    code_token = f"-{codename}-"

    direct_downloads: list[str] = []
    rom_pages: list[str] = []
    for loc in locs:
        low = loc.lower()
        if "/download/" in low and code_token in low and ver_re.search(low):
            direct_downloads.append(loc)
        elif "/rom/" in low and code_token in low and "fastboot-recovery-rom" in low:
            rom_pages.append(loc)

    if len(direct_downloads) == 1:
        return direct_downloads[0]
    if len(direct_downloads) > 1:
        raise ResolveError(
            f"Ambiguous download pages for {codename} {norm_version}: {direct_downloads}",
            EXIT_VERSION_NOT_FOUND,
        )

    if not rom_pages:
        raise ResolveError(
            f"No ROM page found for device codename {codename!r} on xiaomirom.com.",
            EXIT_DEVICE_NOT_FOUND,
        )

    # Order ROM pages by region inferred from ROM ID
    preferred_region = region_from_version(norm_version)
    if preferred_region:
        region_token = f"-{codename}-{preferred_region}-"
        rom_pages.sort(key=lambda u: (0 if region_token in u.lower() else 1, u))

    # Only probe the matching region first when available; otherwise check all pages for the codename
    candidates = rom_pages
    if preferred_region:
        exact_region = [u for u in rom_pages if f"-{codename}-{preferred_region}-" in u.lower()]
        if exact_region:
            candidates = exact_region + [u for u in rom_pages if u not in exact_region]

    matched_downloads: list[str] = []
    for rom_url in candidates:
        log(f"Checking ROM page {rom_url}")
        html = http_get_text(opener, rom_url, timeout=timeout)
        hits = find_download_urls_in_rom_page(html, codename, norm_version)
        if hits:
            for h in hits:
                if h not in matched_downloads:
                    matched_downloads.append(h)
            break

    if not matched_downloads:
        raise ResolveError(
            f"Version {norm_version} not found for {codename} across {len(candidates)} ROM page(s).",
            EXIT_VERSION_NOT_FOUND,
        )
    if len(matched_downloads) > 1:
        raise ResolveError(
            f"Ambiguous download pages for {codename} {norm_version}: {matched_downloads}",
            EXIT_VERSION_NOT_FOUND,
        )
    return matched_downloads[0]


def mirror_priority(url: str) -> int | None:
    parsed = urllib.parse.urlparse(url)
    host = (parsed.hostname or "").lower()
    if host == "cdnorg.d.miui.com":
        return 0
    if host.startswith("bkt-sgp") and host.endswith(".aliyuncs.com"):
        return 1
    return None


def extract_preferred_recovery_url(html: str, codename: str, norm_version: str) -> str:
    prefix = f"/{norm_version}/{codename}-ota_full-{norm_version}-"
    prefix_low = prefix.lower()
    candidates: list[tuple[int, str]] = []
    seen: set[str] = set()

    for raw_url in URL_RE.findall(html):
        url = raw_url.rstrip(".,;:)]}>")
        if url in seen:
            continue
        seen.add(url)
        low = url.lower()
        if not low.endswith(".zip"):
            continue
        if prefix_low not in low:
            continue
        prio = mirror_priority(url)
        if prio is not None:
            candidates.append((prio, url))

    if not candidates:
        raise ResolveError(
            f"Download page did not contain a preferred mirror "
            f"(cdnorg.d.miui.com or bkt-sgp*.aliyuncs.com) for {codename} {norm_version}.",
            EXIT_NO_PREFERRED_MIRROR,
        )

    candidates.sort(key=lambda item: (item[0], item[1]))
    return candidates[0][1]


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Resolve a single preferred Xiaomi Recovery ROM (.zip) download URL "
            "(cdnorg.d.miui.com first, then bkt-sgp*.aliyuncs.com) from xiaomirom.com."
        )
    )
    parser.add_argument(
        "--device",
        required=True,
        help="Xiaomi device codename or repo '<soc>/<device>' spec.",
    )
    parser.add_argument(
        "--version",
        default="",
        help=(
            "ROM version '<a.b.c.d>.<7-char-ID>' (optional leading 'OS'; "
            "defaults to firmware_extract.baseline_version when --device is a repo spec)."
        ),
    )
    parser.add_argument(
        "--rom-slug",
        default="",
        help="Optional explicit xiaomirom.com/rom/<slug>/ slug to skip sitemap lookup.",
    )
    parser.add_argument(
        "--check-head",
        action="store_true",
        help="Verify the resolved URL responds HTTP 200/206 to HEAD.",
    )
    parser.add_argument(
        "--no-cache",
        action="store_true",
        help="Do not read or write the local sitemap cache.",
    )
    parser.add_argument(
        "--cache-ttl",
        type=int,
        default=DEFAULT_CACHE_TTL_SEC,
        help=f"Sitemap cache TTL in seconds (default: {DEFAULT_CACHE_TTL_SEC}).",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT,
        help=f"HTTP timeout in seconds (default: {DEFAULT_TIMEOUT}).",
    )
    parser.add_argument(
        "--proxy",
        default="",
        help="Optional HTTP/HTTPS proxy URL.",
    )
    parser.add_argument(
        "--no-proxy",
        action="store_true",
        help="Bypass HTTP_PROXY / HTTPS_PROXY environment variables.",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return int(exc.code) if isinstance(exc.code, int) else EXIT_BAD_ARGS

    try:
        codename, default_version = resolve_device_and_default_version(args.device)
        raw_version = args.version.strip() or (default_version or "")
        if not raw_version:
            raise ResolveError(
                "Missing --version (required when --device does not specify a baseline_version).",
                EXIT_BAD_ARGS,
            )
        norm_version = normalize_version(raw_version)

        opener = build_opener(proxy=args.proxy.strip(), no_proxy=args.no_proxy)
        dl_page_url = find_download_page_url(
            opener,
            codename=codename,
            norm_version=norm_version,
            rom_slug=args.rom_slug,
            timeout=args.timeout,
            use_cache=not args.no_cache,
            cache_ttl=max(0, args.cache_ttl),
        )
        log(f"Download page: {dl_page_url}")
        dl_html = http_get_text(opener, dl_page_url, timeout=args.timeout)
        rom_url = extract_preferred_recovery_url(dl_html, codename, norm_version)

        if args.check_head:
            http_head_check(opener, rom_url, timeout=args.timeout)
            log("HEAD check passed.")
    except ResolveError as exc:
        log(f"ERROR: {exc}")
        return exc.exit_code
    except KeyboardInterrupt:
        log("Interrupted.")
        return 130

    sys.stdout.write(rom_url + "\n")
    return EXIT_OK


if __name__ == "__main__":
    raise SystemExit(main())
