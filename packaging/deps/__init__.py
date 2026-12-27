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
PATCHES = HERE / "patches"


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


def build_sass_tool(name, prefix, env, jobs, run):
    """Build the host theme compiler without a runtime libsass dependency."""
    version = next(pin[1] for pin in manifest.SHARED if pin[0] == name)
    if name == "libsass":
        run("make", f"-j{jobs}", "BUILD=static", f"LIBSASS_VERSION={version}",
            f"PREFIX={prefix}", "install-static", "install-headers")
    else:
        run(env["CC"], f"-I{prefix}/include", f'-DSASSC_VERSION="{version}"',
            "-c", "sassc.c", "-o", "sassc.o")
        run(env["CXX"], "sassc.o", prefix / "lib/libsass.a", "-ldl",
            "-o", prefix / "bin/sassc")


def runtime_key(packages, *recipe_files):
    """Identify the target's pins, build rules and toolchain inputs."""
    digest = hashlib.sha256(repr((packages, options.SHARED)).encode())
    for path in (Path(__file__), *recipe_files):
        digest.update(path.read_bytes())
    return digest.hexdigest()[:16]


def package_patches(name):
    return sorted((PATCHES / name).glob("*.patch"))


def package_stamp(pin):
    digest = hashlib.sha256(repr(pin).encode())
    for patch in package_patches(pin[0]):
        digest.update(patch.name.encode())
        digest.update(b"\0")
        digest.update(patch.read_bytes())
    return digest.hexdigest()


def build_all(work, packages, build, downloads=DOWNLOADS):
    """Run build(name, source, log) in dependency order, resuming completed packages."""
    for directory in ("logs", "done", "src"):
        (work / directory).mkdir(parents=True, exist_ok=True)
    invalidated = False
    pending = []
    for pin in packages:
        name = pin[0]
        marker = work / "done" / name
        stamp = package_stamp(pin)
        if not invalidated and marker.is_file() and marker.read_text(encoding="utf-8") == stamp:
            continue
        invalidated = True
        pending.append((pin, stamp))
    archives = fetch_all([pin for pin, _ in pending], downloads)
    if pending:
        # Clear invalidated markers before modifying prefix so an interruption resumes safely.
        for (name, _, _, _), _ in pending:
            (work / "done" / name).unlink(missing_ok=True)
    for (name, version, _, _), stamp in pending:
        path = work / "logs" / f"{name}.log"
        print(f"Building {name} {version} ({path})", flush=True)
        source = extract(archives[name], work / "src" / name)
        try:
            with path.open("w", encoding="utf-8") as log:
                for patch in package_patches(name):
                    print(f"Applying {patch.name}", file=log, flush=True)
                    subprocess.run(["patch", "-p1", "-F0", "-i", patch], cwd=source,
                                   stdout=log, stderr=subprocess.STDOUT, check=True)
                build(name, source, log)
        except subprocess.CalledProcessError as error:
            tail = path.read_text(errors="replace").splitlines()[-25:]
            raise RuntimeError(f"Failed building {name} (see {path}):\n" + "\n".join(tail)) from error
        copy_licenses(source, work / "prefix", name, version)
        (work / "done" / name).write_text(stamp, encoding="utf-8")
