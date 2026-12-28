#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check and optionally update native and Flatpak source pins."""

import argparse
import concurrent.futures
import dataclasses
import http.client
import json
import re
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Callable, Optional

sys.dont_write_bytecode = True

PACKAGING = Path(__file__).resolve().parents[1]
if not __package__:
    sys.path.insert(0, str(PACKAGING))
import deps  # noqa: E402

MANIFEST = Path(deps.manifest.__file__)
FLATPAK_YML = PACKAGING / "flatpak/io.github.fanenr.gchat.yml"
DEFAULT_CACHE = deps.DOWNLOADS
USER_AGENT = "gchat-check-deps/1.0"
HTTP_TIMEOUT = 20
HTTP_RETRIES = 3

_FETCH_CACHE: dict[str, str] = {}
_FETCH_LOCK = threading.Lock()
_URL_LOCKS: dict[str, threading.Lock] = {}


@dataclasses.dataclass
class UpstreamInfo:
    version: str
    url: Optional[str] = None
    checksum_url: Optional[str] = None
    note: str = ""


@dataclasses.dataclass
class CheckResult:
    target: str
    name: str
    current: str
    current_url: Optional[str]
    current_sha256: Optional[str]
    latest: Optional[str] = None
    latest_url: Optional[str] = None
    checksum_url: Optional[str] = None
    status: str = "ok"
    note: str = ""
    error: Optional[str] = None
    updatable: bool = True


def fetch_text(url: str, *, use_cache: bool = True) -> str:
    if use_cache:
        with _FETCH_LOCK:
            if url in _FETCH_CACHE:
                return _FETCH_CACHE[url]
            url_lock = _URL_LOCKS.setdefault(url, threading.Lock())
        with url_lock:
            with _FETCH_LOCK:
                if url in _FETCH_CACHE:
                    return _FETCH_CACHE[url]
            text = _fetch_text_uncached(url)
            with _FETCH_LOCK:
                _FETCH_CACHE[url] = text
            return text
    return _fetch_text_uncached(url)


def _fetch_text_uncached(url: str) -> str:
    last_error: Optional[Exception] = None
    for attempt in range(1, HTTP_RETRIES + 1):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT) as resp:
                return resp.read().decode("utf-8", errors="replace")
        except urllib.error.HTTPError as exc:
            if 400 <= exc.code < 500:
                raise
            last_error = exc
        except (OSError, urllib.error.URLError, http.client.HTTPException) as exc:
            last_error = exc
        if attempt < HTTP_RETRIES:
            time.sleep(0.5 * attempt)
    assert last_error is not None
    raise last_error


def fetch_json(url: str):
    return json.loads(fetch_text(url))


def parse_version(ver: str) -> tuple[int, ...]:
    return tuple(int(part) for part in re.findall(r"\d+", ver))


def is_prerelease(ver: str) -> bool:
    return bool(re.search(r"(?:alpha|beta|rc|dev|pre)", ver, re.IGNORECASE))


def format_higher_note(label: str, candidates: list[str], chosen: str) -> str:
    chosen_key = parse_version(chosen)
    higher = [v for v in candidates if parse_version(v) > chosen_key]
    if not higher:
        return ""
    top = max(higher, key=parse_version)
    return f"{label}: {top}"


def check_gnome(
    module: str,
    *,
    even_minor: bool = True,
    major: Optional[int] = None,
    minor_lt: Optional[int] = None,
) -> Callable[[str, bool], UpstreamInfo]:
    def _fetch(current: str, include_mainline: bool) -> UpstreamInfo:
        del current, include_mainline
        base = f"https://download.gnome.org/sources/{module}"
        data = fetch_json(f"{base}/cache.json")
        files_map = data[1].get(module, {})
        all_versions = data[2].get(module, [])

        stable = []
        dev = []
        for ver in all_versions:
            if not re.fullmatch(r"\d+(?:\.\d+)+", ver):
                continue
            nums = parse_version(ver)
            if major is not None and nums[0] != major:
                continue
            if is_prerelease(ver):
                dev.append(ver)
                continue
            if minor_lt is not None and len(nums) >= 2 and nums[1] >= minor_lt:
                dev.append(ver)
                continue
            if even_minor and len(nums) >= 2 and nums[1] % 2 != 0:
                dev.append(ver)
                continue
            info = files_map.get(ver, {})
            if "tar.xz" not in info and "tar.gz" not in info:
                continue
            stable.append(ver)

        if not stable:
            raise RuntimeError(f"No stable release found in GNOME cache for {module}")

        latest = max(stable, key=parse_version)
        entry = files_map[latest]
        tar_rel = entry.get("tar.xz") or entry.get("tar.gz")
        sha_rel = entry.get("sha256sum")
        note = format_higher_note("dev", dev, latest)
        return UpstreamInfo(
            version=latest,
            url=f"{base}/{tar_rel}",
            checksum_url=f"{base}/{sha_rel}" if sha_rel else None,
            note=note,
        )

    return _fetch


def fetch_github_atom_tags(repo: str) -> list[str]:
    ns = {"a": "http://www.w3.org/2005/Atom"}
    for feed in ("releases.atom", "tags.atom"):
        xml_text = fetch_text(f"https://github.com/{repo}/{feed}")
        root = ET.fromstring(xml_text)
        tags = []
        for entry in root.findall("a:entry", ns):
            link = entry.find("a:link", ns)
            href = link.attrib.get("href", "") if link is not None else ""
            tag = href.rstrip("/").split("/")[-1]
            if not tag:
                tag = entry.findtext("a:title", "", ns).strip()
            if tag:
                tags.append(tag)
        if tags:
            return tags
    raise RuntimeError(f"No releases or tags found on GitHub for {repo}")


def check_github(
    repo: str,
    tag_pattern: str,
    url_template: str,
    *,
    even_minor: bool = False,
    skip_patch_ge: Optional[int] = None,
    checksum_template: Optional[str] = None,
) -> Callable[[str, bool], UpstreamInfo]:
    regex = re.compile(tag_pattern)

    def _fetch(current: str, include_mainline: bool) -> UpstreamInfo:
        del current, include_mainline
        tags = fetch_github_atom_tags(repo)
        stable = []
        dev = []
        for tag in tags:
            match = regex.fullmatch(tag)
            if not match:
                continue
            ver = match.group(1)
            nums = parse_version(ver)
            if even_minor and len(nums) >= 2 and nums[1] % 2 != 0:
                dev.append(ver)
                continue
            if skip_patch_ge is not None and len(nums) >= 3 and nums[2] >= skip_patch_ge:
                dev.append(ver)
                continue
            stable.append(ver)

        if not stable:
            raise RuntimeError(f"No matching version tags for {repo} (saw {tags[:5]})")

        latest = max(stable, key=parse_version)
        note = format_higher_note("dev", dev, latest)
        return UpstreamInfo(
            version=latest,
            url=url_template.format(version=latest),
            checksum_url=(
                checksum_template.format(version=latest)
                if checksum_template
                else None
            ),
            note=note,
        )

    return _fetch


def check_html_index(
    index_url: str,
    version_pattern: str,
    url_template: str,
    *,
    even_minor: bool = False,
    checksum_template: Optional[str] = None,
) -> Callable[[str, bool], UpstreamInfo]:
    regex = re.compile(version_pattern)

    def _fetch(current: str, include_mainline: bool) -> UpstreamInfo:
        del current, include_mainline
        html = fetch_text(index_url)
        found = set(regex.findall(html))
        stable = []
        dev = []
        for ver in found:
            nums = parse_version(ver)
            if even_minor and len(nums) >= 2 and nums[1] % 2 != 0:
                dev.append(ver)
                continue
            stable.append(ver)

        if not stable:
            raise RuntimeError(f"No versions matched {version_pattern} at {index_url}")

        latest = max(stable, key=parse_version)
        note = format_higher_note("dev", dev, latest)
        return UpstreamInfo(
            version=latest,
            url=url_template.format(version=latest),
            checksum_url=(
                checksum_template.format(version=latest)
                if checksum_template
                else None
            ),
            note=note,
        )

    return _fetch


def check_openssl() -> Callable[[str, bool], UpstreamInfo]:
    def _fetch(current: str, include_mainline: bool) -> UpstreamInfo:
        html = fetch_text("https://openssl-library.org/source/")
        versions = sorted(
            set(re.findall(r"openssl-(\d+\.\d+\.\d+)\.tar\.gz", html)),
            key=parse_version,
        )
        if not versions:
            raise RuntimeError("No releases found on openssl-library.org/source/")

        cur_branch = parse_version(current)[:2]
        same_branch = [v for v in versions if parse_version(v)[:2] == cur_branch]
        mainline = versions[-1]

        if include_mainline or not same_branch:
            latest = mainline
            note = ""
        else:
            latest = same_branch[-1]
            note = (
                f"mainline: {mainline}"
                if parse_version(mainline) > parse_version(latest)
                else ""
            )

        url = (
            f"https://github.com/openssl/openssl/releases/download/"
            f"openssl-{latest}/openssl-{latest}.tar.gz"
        )
        return UpstreamInfo(
            version=latest,
            url=url,
            checksum_url=f"{url}.sha256",
            note=note,
        )

    return _fetch


def check_flathub_gnome_runtime() -> Callable[[str, bool], UpstreamInfo]:
    def _fetch(current: str, include_mainline: bool) -> UpstreamInfo:
        del current, include_mainline
        data = fetch_json("https://flathub.org/api/v2/runtimes")
        versions = []
        for key in data:
            match = re.fullmatch(r"org\.gnome\.Platform/[^/]+/(\d+)", key)
            if match:
                versions.append(match.group(1))
        if not versions:
            raise RuntimeError("No org.gnome.Platform runtimes found on Flathub")
        latest = max(versions, key=parse_version)
        return UpstreamInfo(version=latest, note="Flathub org.gnome.Platform")

    return _fetch


NATIVE_CHECKERS: dict[str, Callable[[str, bool], UpstreamInfo]] = {
    "gettext": check_html_index(
        "https://ftp.gnu.org/gnu/gettext/",
        r"gettext-(\d+(?:\.\d+)+)\.tar\.gz",
        "https://ftpmirror.gnu.org/gnu/gettext/gettext-{version}.tar.gz",
    ),
    "pcre2": check_github(
        "PCRE2Project/pcre2",
        r"pcre2-(\d+\.\d+(?:\.\d+)?)",
        "https://github.com/PCRE2Project/pcre2/releases/download/"
        "pcre2-{version}/pcre2-{version}.tar.bz2",
    ),
    "glib": check_gnome("glib", even_minor=True),
    "pixman": check_html_index(
        "https://cairographics.org/releases/",
        r"pixman-(\d+\.\d+\.\d+)\.tar\.gz",
        "https://cairographics.org/releases/pixman-{version}.tar.gz",
        even_minor=True,
    ),
    "libpng": check_github(
        "pnggroup/libpng",
        r"v(1\.6\.\d+)",
        "https://downloads.sourceforge.net/project/libpng/libpng16/"
        "{version}/libpng-{version}.tar.xz",
    ),
    "cairo": check_html_index(
        "https://cairographics.org/releases/",
        r"cairo-(\d+\.\d+\.\d+)\.tar\.xz",
        "https://cairographics.org/releases/cairo-{version}.tar.xz",
        even_minor=True,
    ),
    "fribidi": check_github(
        "fribidi/fribidi",
        r"v(\d+\.\d+\.\d+)",
        "https://github.com/fribidi/fribidi/releases/download/"
        "v{version}/fribidi-{version}.tar.xz",
    ),
    "harfbuzz": check_github(
        "harfbuzz/harfbuzz",
        r"(\d+\.\d+\.\d+)",
        "https://github.com/harfbuzz/harfbuzz/releases/download/"
        "{version}/harfbuzz-{version}.tar.xz",
    ),
    "pango": check_gnome("pango", even_minor=False, major=1, minor_lt=90),
    "jpeg-turbo": check_github(
        "libjpeg-turbo/libjpeg-turbo",
        r"(\d+\.\d+\.\d+(?:\.\d+)?)",
        "https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/"
        "{version}/libjpeg-turbo-{version}.tar.gz",
        skip_patch_ge=90,
    ),
    "gdk-pixbuf": check_gnome("gdk-pixbuf", even_minor=True),
    "graphene": check_github(
        "ebassi/graphene",
        r"(\d+\.\d+\.\d+)",
        "https://github.com/ebassi/graphene/archive/refs/tags/{version}.tar.gz",
        even_minor=True,
    ),
    "libepoxy": check_gnome("libepoxy", even_minor=False),
    "libsass": check_github(
        "sass/libsass", r"(\d+\.\d+\.\d+)",
        "https://github.com/sass/libsass/archive/refs/tags/{version}.tar.gz",
    ),
    "sassc": check_github(
        "sass/sassc", r"(\d+\.\d+\.\d+)",
        "https://github.com/sass/sassc/archive/refs/tags/{version}.tar.gz",
    ),
    "gtk4": check_gnome("gtk", even_minor=True, major=4),
    "libadwaita": check_gnome("libadwaita", even_minor=False, major=1),
    "gtksourceview5": check_gnome("gtksourceview", even_minor=True, major=5),
    "json-glib": check_gnome("json-glib", even_minor=True, major=1),
    "md4c": check_github(
        "mity/md4c",
        r"(?:v|release-)(\d+\.\d+\.\d+)",
        "https://github.com/mity/md4c/archive/refs/tags/v{version}.tar.gz",
    ),
    "libnghttp2": check_github(
        "nghttp2/nghttp2",
        r"v(\d+\.\d+\.\d+)",
        "https://github.com/nghttp2/nghttp2/releases/download/"
        "v{version}/nghttp2-{version}.tar.gz",
    ),
    "libpsl": check_github(
        "rockdaboot/libpsl",
        r"(\d+\.\d+\.\d+)",
        "https://github.com/rockdaboot/libpsl/releases/download/"
        "{version}/libpsl-{version}.tar.gz",
    ),
    "libsoup": check_gnome("libsoup", even_minor=True, major=3),
    "openssl": check_openssl(),
    "glib-networking": check_gnome("glib-networking", even_minor=True),
    "adwaita-icon-theme": check_gnome("adwaita-icon-theme", even_minor=False),
    "hicolor-icon-theme": check_html_index(
        "https://icon-theme.freedesktop.org/releases/",
        r"hicolor-icon-theme-(\d+(?:\.\d+)+)\.tar\.xz",
        "https://icon-theme.freedesktop.org/releases/"
        "hicolor-icon-theme-{version}.tar.xz",
    ),
    "ca-certificates": check_html_index(
        "https://curl.se/docs/caextract.html",
        r"cacert-(\d{4}-\d{2}-\d{2})\.pem",
        "https://curl.se/ca/cacert-{version}.pem",
        checksum_template="https://curl.se/ca/cacert-{version}.pem.sha256",
    ),
}

FLATPAK_MD4C_CHECKER = check_github(
    "mity/md4c",
    r"(?:v|release-)(\d+\.\d+\.\d+)",
    "https://codeload.github.com/mity/md4c/tar.gz/refs/tags/v{version}",
)


def parse_flatpak_manifest(path: Path) -> list[tuple[str, str, Optional[str], Optional[str]]]:
    text = path.read_text(encoding="utf-8")
    items: list[tuple[str, str, Optional[str], Optional[str]]] = []

    rt_match = re.search(r"^runtime-version:\s*['\"]?([^'\"\s]+)['\"]?\s*$", text, re.M)
    if rt_match:
        items.append(("gnome-runtime", rt_match.group(1), None, None))

    md4c_block = re.search(
        r"^\s*-\s+name:\s*md4c\b.*?(?=^\s*-\s+name:|\Z)",
        text,
        re.M | re.S,
    )
    if md4c_block:
        block = md4c_block.group(0)
        url_match = re.search(r"^\s*url:\s*(\S+)\s*$", block, re.M)
        sha_match = re.search(r"^\s*sha256:\s*([0-9a-fA-F]{64})\s*$", block, re.M)
        if url_match:
            url = url_match.group(1)
            ver_match = re.search(r"(?:v|release-)(\d+\.\d+\.\d+)", url)
            ver = ver_match.group(1) if ver_match else "unknown"
            sha = sha_match.group(1) if sha_match else None
            items.append(("md4c", ver, url, sha))

    return items


def build_jobs(target: str, packages: set[str]) -> list[tuple[CheckResult, Optional[Callable]]]:
    jobs: list[tuple[CheckResult, Optional[Callable]]] = []

    # A shared pin has one upstream check and one write, even for --target all.
    groups = {
        "shared": deps.manifest.SHARED,
        "macos": (*deps.manifest.MACOS_ONLY, deps.manifest.CACERT),
        "appimage": deps.manifest.APPIMAGE_ONLY,
    }
    for group, pins in groups.items():
        if target not in ("all", group) and not (
            group == "shared" and target in ("macos", "appimage")
        ):
            continue
        for name, version, url, sha256 in pins:
            if packages and name not in packages:
                continue
            item = CheckResult(
                target=group,
                name=name,
                current=version,
                current_url=url,
                current_sha256=sha256,
            )
            jobs.append((item, NATIVE_CHECKERS.get(name)))

    if target in ("all", "flatpak") and FLATPAK_YML.is_file():
        for name, version, url, sha256 in parse_flatpak_manifest(FLATPAK_YML):
            if packages and name not in packages:
                continue
            item = CheckResult(
                target="flatpak",
                name=name,
                current=version,
                current_url=url,
                current_sha256=sha256,
                updatable=(name != "gnome-runtime"),
            )
            checker = (
                check_flathub_gnome_runtime()
                if name == "gnome-runtime"
                else FLATPAK_MD4C_CHECKER
            )
            jobs.append((item, checker))

    return jobs


def check_snapshot(item: CheckResult, repo: str, include_mainline: bool) -> CheckResult:
    item.status = "PINNED"
    item.updatable = False
    item.note = "Fixed commit; use --include-mainline to compare upstream"
    if not include_mainline:
        return item

    branch = "master" if item.name in {"glib-networking", "gtksourceview5"} else "main"
    branch_ref = f"refs/heads/{branch}"
    try:
        refs = subprocess.check_output(
            ["git", "ls-remote", "--refs", repo + ".git", branch_ref, "refs/tags/*"],
            text=True, timeout=HTTP_TIMEOUT, stderr=subprocess.PIPE,
        )
        main = None
        stable = []
        for line in refs.splitlines():
            sha, ref = line.split()
            if ref == branch_ref:
                main = sha
            match = re.fullmatch(r"refs/tags/(\d+\.\d+\.\d+)", ref)
            if not match:
                continue
            version = match.group(1)
            major, minor, _ = parse_version(version)
            if major == parse_version(item.current)[0] and (
                minor < 90 if item.name == "pango" else minor % 2 == 0
            ):
                stable.append(version)
        if not main or not stable:
            raise ValueError(f"Missing {branch} branch or stable tags in {repo}")
        item.latest = max(stable, key=parse_version)
        item.note = f"Latest stable shown; {branch}: {main[:10]}; manual update only"
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        item.status = "ERROR"
        item.error = str(exc)
    return item


def run_check(
    item: CheckResult,
    checker: Optional[Callable[[str, bool], UpstreamInfo]],
    include_mainline: bool,
) -> CheckResult:
    snapshot = re.fullmatch(
        r"(https://github.com/GNOME/(?:glib-networking|gtk|pango|gtksourceview))"
        r"/archive/[0-9a-f]{40}\.tar\.gz",
        item.current_url or "",
    )
    if snapshot:
        return check_snapshot(item, snapshot.group(1), include_mainline)
    if checker is None:
        if item.target == "appimage":
            item.status = "MANUAL"
            item.updatable = False
            item.note = "Linux-only pin; check upstream manually"
            return item
        item.status = "ERROR"
        item.error = f"No upstream checker configured for {item.name}"
        return item

    try:
        upstream = checker(item.current, include_mainline)
    except (OSError, RuntimeError, ValueError, urllib.error.URLError, ET.ParseError) as exc:
        item.status = "ERROR"
        item.error = str(exc)
        return item

    item.latest = upstream.version
    item.latest_url = upstream.url
    item.checksum_url = upstream.checksum_url
    item.note = upstream.note

    if parse_version(upstream.version) > parse_version(item.current):
        item.status = "UPDATE"
    else:
        item.status = "ok"
    return item


def parse_expected_sha256(checksum_text: str, filename: str) -> Optional[str]:
    lines = [line.strip() for line in checksum_text.splitlines() if line.strip()]
    for line in lines:
        match = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if match and Path(match.group(2).strip()).name == filename:
            return match.group(1).lower()
    if len(lines) == 1:
        match = re.match(r"^([0-9a-fA-F]{64})$", lines[0])
        if match:
            return match.group(1).lower()
    return None


def download_and_hash(
    url: str,
    cache_dir: Path,
    checksum_url: Optional[str] = None,
    cache_name: Optional[str] = None,
) -> str:
    cache_dir.mkdir(parents=True, exist_ok=True)
    filename = cache_name or Path(url).name
    dest = cache_dir / filename
    tmp = dest.with_name(dest.name + ".part")

    last_error: Optional[Exception] = None
    for attempt in range(1, HTTP_RETRIES + 1):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=60) as resp, tmp.open("wb") as out:
                while True:
                    chunk = resp.read(1 << 16)
                    if not chunk:
                        break
                    out.write(chunk)
            last_error = None
            break
        except urllib.error.HTTPError as exc:
            tmp.unlink(missing_ok=True)
            if 400 <= exc.code < 500:
                raise
            last_error = exc
        except (OSError, urllib.error.URLError, http.client.HTTPException) as exc:
            tmp.unlink(missing_ok=True)
            last_error = exc
        if attempt < HTTP_RETRIES:
            time.sleep(0.5 * attempt)
    if last_error is not None:
        raise last_error

    actual = deps.sha256_file(tmp)
    if tmp.stat().st_size == 0:
        tmp.unlink(missing_ok=True)
        raise RuntimeError(f"Downloaded empty archive from {url}")

    if checksum_url:
        try:
            checksum_text = fetch_text(checksum_url)
        except (OSError, urllib.error.URLError) as exc:
            tmp.unlink(missing_ok=True)
            raise RuntimeError(f"Failed to fetch upstream checksum {checksum_url}: {exc}") from exc
        expected = parse_expected_sha256(checksum_text, Path(url).name)
        if expected is None:
            tmp.unlink(missing_ok=True)
            raise RuntimeError(f"Could not parse SHA256 for {Path(url).name} from {checksum_url}")
        if actual != expected:
            tmp.unlink(missing_ok=True)
            raise RuntimeError(
                f"Upstream SHA256 mismatch for {Path(url).name}: "
                f"expected {expected}, got {actual}"
            )

    tmp.replace(dest)
    return actual


def update_manifest(path: Path, updates: list[tuple[CheckResult, str]], dry_run: bool) -> None:
    text = path.read_text(encoding="utf-8")
    new_text = text

    for item, new_sha in updates:
        if not item.updatable:
            raise ValueError(f"Cannot automatically update {item.name}")
        pattern = re.compile(
            r'(\(\s*"'
            + re.escape(item.name)
            + r'",\s*")'
            + re.escape(item.current)
            + r'(",\s*")'
            + re.escape(item.current_url or "")
            + r'(",\s*")'
            + re.escape(item.current_sha256 or "")
            + r'(",\s*\))',
            re.S,
        )
        updated, count = pattern.subn(
            lambda m, it=item, sha=new_sha: (
                f"{m.group(1)}{it.latest}{m.group(2)}{it.latest_url}"
                f"{m.group(3)}{sha}{m.group(4)}"
            ),
            new_text,
        )
        if count != 1:
            raise RuntimeError(
                f"Expected 1 entry for {item.name} in {path}, matched {count}"
            )
        new_text = updated

    if not dry_run and new_text != text:
        path.write_text(new_text, encoding="utf-8")


def update_flatpak_yml(
    path: Path,
    updates: list[tuple[CheckResult, Optional[str]]],
    dry_run: bool,
) -> None:
    text = path.read_text(encoding="utf-8")
    new_text = text

    for item, new_sha in updates:
        if item.name == "gnome-runtime":
            pattern = re.compile(
                r"(^runtime-version:\s*['\"]?)"
                + re.escape(item.current)
                + r"(['\"]?\s*$)",
                re.M,
            )
            updated, count = pattern.subn(
                lambda m, it=item: f"{m.group(1)}{it.latest}{m.group(2)}",
                new_text,
            )
            if count != 1:
                raise RuntimeError(f"Expected 1 runtime-version in {path}, matched {count}")
            new_text = updated
        elif item.name == "md4c":
            assert new_sha is not None and item.latest_url is not None
            pattern = re.compile(
                r"(^\s*url:\s*)"
                + re.escape(item.current_url or "")
                + r"(\s*\n\s*sha256:\s*)"
                + re.escape(item.current_sha256 or "")
                + r"(\s*$)",
                re.M,
            )
            updated, count = pattern.subn(
                lambda m, it=item, sha=new_sha: (
                    f"{m.group(1)}{it.latest_url}{m.group(2)}{sha}{m.group(3)}"
                ),
                new_text,
            )
            if count != 1:
                raise RuntimeError(f"Expected 1 md4c archive entry in {path}, matched {count}")
            new_text = updated

    if not dry_run and new_text != text:
        path.write_text(new_text, encoding="utf-8")


def print_table(results: list[CheckResult], outdated_only: bool) -> None:
    rows = [
        r for r in results
        if not outdated_only or r.status in ("UPDATE", "ERROR")
    ]
    if not rows:
        print("No updates or errors in automated checks.")
        return

    headers = ("Target", "Package", "Current", "Latest", "Status", "Note")
    table = [headers]
    for r in rows:
        note = r.error if r.error else r.note
        table.append((
            r.target,
            r.name,
            r.current,
            r.latest or "-",
            r.status,
            note,
        ))

    widths = [max(len(row[i]) for row in table) for i in range(len(headers))]
    fmt = "  ".join(f"{{:{w}}}" for w in widths[:-1]) + "  {}"
    print(fmt.format(*headers).rstrip())
    print("  ".join("-" * w for w in widths))
    for row in table[1:]:
        print(fmt.format(*row).rstrip())

    total = len(results)
    updates = sum(1 for r in results if r.status == "UPDATE")
    errors = sum(1 for r in results if r.status == "ERROR")
    manual = sum(1 for r in results if r.status == "MANUAL")
    pinned = sum(1 for r in results if r.status == "PINNED")
    print(f"\n{total} item(s): {total - updates - errors - manual - pinned} ok, "
          f"{updates} update(s), {errors} error(s), {manual} manual, {pinned} pinned.")


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=__doc__
    )
    parser.add_argument(
        "--target",
        choices=("all", "shared", "macos", "appimage", "flatpak"),
        default="all",
        help="macos and appimage include shared pins. Linux-only pins are manual.",
    )
    parser.add_argument(
        "--package",
        nargs="+",
        default=[],
        metavar="NAME",
        help="Only check/update specific package name(s)",
    )
    parser.add_argument(
        "-o", "--outdated",
        action="store_true",
        help="Only show outdated or failed entries",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        dest="as_json",
        help="Output results as JSON",
    )
    parser.add_argument(
        "--update",
        action="store_true",
        help="Download updated archives, verify SHA256, and rewrite manifest files",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="With --update, fetch and verify hashes without modifying files",
    )
    parser.add_argument(
        "--include-mainline",
        action="store_true",
        help="Compare pinned snapshots with stable tags and upstream branches via Git; track mainline for LTS packages",
    )
    parser.add_argument(
        "--include-runtime",
        action="store_true",
        help="With --update, also bump Flatpak runtime-version",
    )
    parser.add_argument(
        "--cache",
        type=Path,
        default=DEFAULT_CACHE,
        help=f"Download cache directory for --update (default: {DEFAULT_CACHE})",
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=4,
        help="Maximum concurrent upstream requests (default: 4)",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    package_filter = set(args.package)
    jobs = build_jobs(args.target, package_filter)
    if not jobs:
        print("No matching dependencies found.", file=sys.stderr)
        return 2

    ordered: list[Optional[CheckResult]] = [None] * len(jobs)
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        future_map = {
            pool.submit(run_check, item, checker, args.include_mainline): idx
            for idx, (item, checker) in enumerate(jobs)
        }
        for future in concurrent.futures.as_completed(future_map):
            ordered[future_map[future]] = future.result()

    results = [r for r in ordered if r is not None]

    if args.as_json:
        print(json.dumps([dataclasses.asdict(r) for r in results], indent=2))
    else:
        print_table(results, args.outdated)

    errors = [r for r in results if r.status == "ERROR"]
    updates = [r for r in results if r.status == "UPDATE"]

    if args.update and updates:
        native_updates: list[tuple[CheckResult, str]] = []
        flatpak_updates: list[tuple[CheckResult, Optional[str]]] = []

        for item in updates:
            if item.target == "flatpak" and item.name == "gnome-runtime":
                if args.include_runtime:
                    flatpak_updates.append((item, None))
                else:
                    print(
                        f"Skipping flatpak gnome-runtime ({item.current} -> {item.latest}); "
                        "pass --include-runtime to update it.",
                        file=sys.stderr,
                    )
                continue

            if not item.latest_url:
                raise RuntimeError(f"Missing download URL for {item.target}:{item.name}")

            cache_name = None
            if item.target == "flatpak" and item.name == "md4c":
                cache_name = f"md4c-v{item.latest}.tar.gz"
            print(f"Fetching {item.target}:{item.name} {item.latest} ...", file=sys.stderr)
            sha256 = download_and_hash(
                item.latest_url,
                args.cache,
                checksum_url=item.checksum_url,
                cache_name=cache_name,
            )
            prefix = "[dry-run] " if args.dry_run else ""
            print(
                f"{prefix}{item.target}:{item.name} {item.current} -> {item.latest} "
                f"(sha256: {sha256})",
                file=sys.stderr,
            )
            if item.target == "flatpak":
                flatpak_updates.append((item, sha256))
            else:
                native_updates.append((item, sha256))

        if native_updates:
            update_manifest(MANIFEST, native_updates, args.dry_run)
        if flatpak_updates:
            update_flatpak_yml(FLATPAK_YML, flatpak_updates, args.dry_run)

        if not args.dry_run and (native_updates or flatpak_updates):
            print("Updated manifest files.", file=sys.stderr)

    if errors:
        return 2
    if updates and (not args.update or args.dry_run):
        return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(f"Dependency check failed: {error}")
