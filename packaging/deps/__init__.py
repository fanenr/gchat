# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Source verification and runtime builds shared by the native packagers."""

from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

from . import manifest, options

HERE = Path(__file__).resolve().parent
CACHE = HERE.parents[1] / ".cache"
DOWNLOADS = CACHE / "deps/downloads"
GTK_PATCH = HERE / "gtk-runtime.patch"


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_sha256(path, expected):
    actual = sha256_file(path)
    if actual != expected:
        raise ValueError(
            f"SHA256 mismatch for {path.name}: expected {expected}, got {actual}"
        )


def fetch_verified(package, downloads=DOWNLOADS):
    _, _, url, digest = package
    dest = downloads / Path(url).name
    if dest.is_file() and sha256_file(dest) == digest:
        return dest

    # Publish only complete archives, even if both packagers run concurrently.
    downloads.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=downloads) as directory:
        tmp = Path(directory) / dest.name
        subprocess.run(
            ["curl", "-fsSL", "--retry", "3", "-o", str(tmp), url], check=True
        )
        verify_sha256(tmp, digest)
        tmp.replace(dest)
    return dest


def fetch_all(packages, downloads=DOWNLOADS):
    packages = tuple(packages)
    if (len({pkg[0] for pkg in packages}) != len(packages) or
            len({Path(pkg[2]).name for pkg in packages}) != len(packages)):
        raise ValueError("Duplicate package or archive name")
    with ThreadPoolExecutor(max_workers=6) as pool:
        paths = pool.map(lambda pkg: fetch_verified(pkg, downloads), packages)
        return {pkg[0]: path for pkg, path in zip(packages, paths)}


def extract(tarball, dest_dir):
    if dest_dir.exists():
        shutil.rmtree(dest_dir)
    dest_dir.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tarball) as tf:
        if hasattr(tarfile, "data_filter"):
            tf.extractall(dest_dir, filter="data")
        else:
            tf.extractall(dest_dir)
    entries = [p for p in dest_dir.iterdir() if not p.name.startswith(".")]
    return entries[0] if len(entries) == 1 and entries[0].is_dir() else dest_dir


def copy_licenses(src_dir, prefix, name, version):
    dest = prefix / "share/gchat-licenses" / name / version
    if dest.exists():
        shutil.rmtree(dest)
    prefixes = ("COPYING", "COPYRIGHT", "LICENSE", "NOTICE")
    for item in src_dir.iterdir():
        if item.is_file() and item.name.upper().startswith(prefixes):
            dest.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(item, dest / item.name)
        elif item.is_dir() and item.name.upper() == "LICENSES":
            dest.mkdir(parents=True, exist_ok=True)
            shutil.copytree(item, dest / item.name)
    # Include bundled subproject licenses (such as ministream inside libadwaita).
    subprojects = src_dir / "subprojects"
    if subprojects.is_dir():
        for sub in subprojects.iterdir():
            if not sub.is_dir():
                continue
            for item in sub.iterdir():
                if item.is_file() and item.name.upper().startswith(prefixes):
                    sub_dest = dest / sub.name
                    sub_dest.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(item, sub_dest / item.name)


def runtime_key(packages, *recipe_files):
    """Identify the target's pins, build rules, patches and toolchain inputs."""
    digest = hashlib.sha256(repr((packages, options.SHARED)).encode())
    for path in (Path(__file__), GTK_PATCH, *recipe_files):
        digest.update(path.read_bytes())
    return digest.hexdigest()[:16]


def build_all(work, packages, build, downloads=DOWNLOADS):
    """Run build(name, source, log) in dependency order, resuming completed packages."""
    for directory in ("logs", "done", "src"):
        (work / directory).mkdir(parents=True, exist_ok=True)
    pending = [pin for pin in packages if not (work / "done" / pin[0]).exists()]
    archives = fetch_all(pending, downloads)
    for name, version, _, _ in pending:
        path = work / "logs" / f"{name}.log"
        print(f"Building {name} {version} ({path})", flush=True)
        source = extract(archives[name], work / "src" / name)
        try:
            with path.open("w", encoding="utf-8") as log:
                if name == "gtk4":
                    subprocess.run(["patch", "-p1", "-F0", "-i", GTK_PATCH], cwd=source,
                                   stdout=log, stderr=subprocess.STDOUT, check=True)
                build(name, source, log)
        except subprocess.CalledProcessError as error:
            tail = path.read_text(errors="replace").splitlines()[-25:]
            raise RuntimeError(f"Failed building {name} (see {path}):\n" + "\n".join(tail)) from error
        copy_licenses(source, work / "prefix", name, version)
        (work / "done" / name).touch()
