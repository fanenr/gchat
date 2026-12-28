# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

from deps.manifest import DMG
from macos import recipes

ARCH = recipes.ARCH
SYSTEM_PATHS = ("/usr/lib/", "/System/Library/")
LOAD_DYLIB = {
    "LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB",
    "LC_LAZY_LOAD_DYLIB", "LC_LOAD_UPWARD_DYLIB",
}
REPO = HERE.parent.parent


def run(*args, env=None):
    subprocess.run(args, check=True, env=env)


def read(*args, env=None):
    return subprocess.check_output(args, text=True, env=env).strip()


def parse_version(value):
    return tuple(int(part) for part in value.split("."))


def load_commands(path):
    output = read("otool", "-arch", ARCH, "-l", path)
    for block in re.split(r"^Load command \d+\n", output, flags=re.M)[1:]:
        cmd = re.search(r"^\s*cmd (\S+)$", block, flags=re.M).group(1)
        value = re.search(
            r"^\s*(?:name|path) (.+) \(offset \d+\)$", block, flags=re.M
        )
        if cmd in {"LC_BUILD_VERSION", "LC_VERSION_MIN_MACOSX"}:
            value = re.search(r"^\s*(?:minos|version) ([\d.]+)$", block, re.M)
        yield cmd, value.group(1) if value else None


def expanded(path, origin, executable):
    if path.startswith("@loader_path/"):
        return origin.parent / path.removeprefix("@loader_path/")
    if path.startswith("@executable_path/"):
        return executable.parent / path.removeprefix("@executable_path/")
    return Path(path)


def render_iconset(work, iconset, svg, prefix, build_dir, env):
    renderer = work / "render-icon"
    cflags = read("pkg-config", "--cflags", "gtk4", "cairo", env=env).split()
    libs = read("pkg-config", "--libs", "gtk4", "cairo", env=env).split()
    run(
        "clang", "-Wall", "-Wextra", "-Werror",
        "-isysroot", env["SDKROOT"], "-I", str(build_dir),
        str(HERE / "render-icon.c"), "-o", str(renderer),
        *cflags, *libs, f"-Wl,-rpath,{prefix}/lib",
        env=env,
    )
    run(renderer, svg, iconset, env=env)


def assemble_app(work, binary, info, svg, catalogs, prefix, env):
    app = work / "payload/gchat.app"
    resources = app / "Contents/Resources"
    macos = app / "Contents/MacOS"
    macos.mkdir(parents=True)
    resources.mkdir()
    shutil.copyfile(binary, macos / "gchat")
    shutil.copyfile(info, app / "Contents/Info.plist")

    for catalog in catalogs:
        language = catalog.parent.parent.name
        destination = resources / "locale" / language / "LC_MESSAGES"
        destination.mkdir(parents=True)
        shutil.copyfile(catalog, destination / "gchat.mo")

    iconset = work / "gchat.iconset"
    iconset.mkdir()
    render_iconset(work, iconset, svg, prefix, info.parent, env)
    run("iconutil", "-c", "icns", "-o", resources / "gchat.icns", iconset)
    return app


class Runtime:
    def __init__(self, app, binary, prefix, deployment_target):
        self.app = app
        self.binary = binary.resolve()
        self.prefix = prefix.resolve()
        self.target = parse_version(deployment_target)
        self.frameworks = app / "Contents/Frameworks"
        self.resources = app / "Contents/Resources"
        self.frameworks.mkdir()
        self.objects = {}
        self.pending = []
        self.minimum = ()
        self.main_paths = self.search_paths(self.binary) + [self.prefix / "lib"]
        self.add(self.binary, app / "Contents/MacOS/gchat")

    def add(self, source, destination=None):
        source = source.resolve(strict=True)
        if source in self.objects:
            return self.objects[source]
        if source != self.binary and not source.is_relative_to(self.prefix):
            raise ValueError(f"Dependency outside isolated prefix: {source}")
        if destination is None:
            destination = self.frameworks / source.name
        if destination in self.objects.values():
            raise ValueError(f"Duplicate destination: {destination.name}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        archs = read("lipo", "-archs", source).split()
        if ARCH not in archs:
            raise ValueError(f"Missing {ARCH} slice: {source}")
        if len(archs) > 1:
            run("lipo", source, "-thin", ARCH, "-output", destination)
        elif source != self.binary:
            shutil.copyfile(source, destination)
        destination.chmod(0o755)
        self.objects[source] = destination
        self.pending.append(source)
        return destination

    def search_paths(self, source):
        return [expanded(path, source, self.binary)
                for cmd, path in load_commands(source) if cmd == "LC_RPATH"]

    def resolve(self, path, source, paths):
        if path.startswith("@rpath/"):
            tail = path.removeprefix("@rpath/")
            candidates = (directory / tail for directory in paths)
        else:
            candidates = (expanded(path, source, self.binary),)
        for candidate in candidates:
            if candidate.is_absolute() and candidate.is_file():
                return candidate
        raise ValueError(f"Cannot resolve {path} from {source}")

    def install(self):
        while self.pending:
            source = self.pending.pop()
            destination = self.objects[source]
            commands = list(load_commands(source))
            paths = [expanded(path, source, self.binary)
                     for cmd, path in commands if cmd == "LC_RPATH"]
            changes = []
            minimum = ()
            if any(cmd == "LC_CODE_SIGNATURE" for cmd, _ in commands):
                run("codesign", "--remove-signature", destination)
            for cmd, value in commands:
                if cmd == "LC_RPATH":
                    changes.extend(("-delete_rpath", value))
                elif cmd == "LC_ID_DYLIB":
                    changes.extend(("-id", "@rpath/" + destination.name))
                elif cmd in LOAD_DYLIB and not value.startswith(SYSTEM_PATHS):
                    target = self.add(self.resolve(value, source,
                                                   paths + self.main_paths))
                    relative = os.path.relpath(target, destination.parent)
                    changes.extend(("-change", value, "@loader_path/" + relative))
                elif cmd in {"LC_BUILD_VERSION", "LC_VERSION_MIN_MACOSX"}:
                    minimum = parse_version(value)
            if not minimum:
                raise ValueError(f"Missing macOS deployment target: {source}")
            if minimum > self.target:
                raise ValueError(
                    f"Deployment target exceeded: {destination.name}: "
                    f"{'.'.join(map(str, minimum))} > "
                    f"{'.'.join(map(str, self.target))}"
                )
            self.minimum = max(self.minimum, minimum)
            if changes:
                run("install_name_tool", *changes, destination)
            run("strip", "-x", destination)

        self.verify()
        info_path = self.app / "Contents/Info.plist"
        info = plistlib.loads(info_path.read_bytes())
        info["LSMinimumSystemVersion"] = ".".join(map(str, self.minimum))
        info_path.write_bytes(plistlib.dumps(info))
        return info

    def verify(self):
        paths = {path.resolve() for path in self.objects.values()}
        for path in paths:
            for cmd, value in load_commands(path):
                if cmd == "LC_RPATH":
                    raise ValueError(f"Unexpected runpath: {path}: {value}")
                if cmd not in LOAD_DYLIB or value.startswith(SYSTEM_PATHS):
                    continue
                if (not value.startswith("@loader_path/") or
                        expanded(value, path, self.binary).resolve() not in paths):
                    raise ValueError(f"Unbundled dependency: {path}: {value}")

    def install_data(self, catalogs):
        share = self.resources / "share"

        # macOS uses native cursors; omit X11 cursor themes from Adwaita.
        shutil.copytree(
            self.prefix / "share/icons/Adwaita",
            share / "icons/Adwaita",
            ignore=shutil.ignore_patterns("cursors"),
        )
        shutil.copytree(
            self.prefix / "share/icons/hicolor",
            share / "icons/hicolor",
        )
        gtksourceview_data = self.prefix / "share/gtksourceview-5"
        if gtksourceview_data.is_dir():
            shutil.copytree(gtksourceview_data, share / "gtksourceview-5")

        languages = {catalog.parent.parent.name for catalog in catalogs}
        domains = ("glib20.mo", "gtk40.mo", "libadwaita.mo", "gtksourceview-5.mo")
        for language in sorted(languages):
            relative = Path(language) / "LC_MESSAGES"
            destination = share / "locale" / relative
            for domain in domains:
                source = self.prefix / "share/locale" / relative / domain
                if source.is_file():
                    destination.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(source, destination / domain)

        schemas = share / "glib-2.0/schemas"
        schema_source = self.prefix / "share/glib-2.0/schemas"
        schemas.mkdir(parents=True)
        for path in schema_source.glob("org.gtk.gtk4.*.gschema.xml"):
            shutil.copyfile(path, schemas / path.name)
        run(self.prefix / "bin/glib-compile-schemas", "--strict", schemas)

        certs = self.prefix / "share/ca-certificates/cacert.pem"
        shutil.copyfile(certs, self.resources / "cacert.pem")

        gio = self.prefix / "lib/gio/modules/libgioopenssl.so"
        self.add(gio, self.frameworks / "gio/modules" / gio.name)

    def install_licenses(self, license_file):
        licenses = self.resources / "Licenses"
        licenses.mkdir()
        shutil.copyfile(license_file, licenses / "gchat.txt")
        src_licenses = self.prefix / "share/gchat-licenses"
        if src_licenses.is_dir():
            for entry in sorted(src_licenses.iterdir()):
                if entry.is_dir():
                    shutil.copytree(entry, licenses / entry.name)
        rows = ["Package\tVersion\tURL\tSHA256"]
        for name, version, url, sha256 in DMG:
            rows.append(f"{name}\t{version}\t{url}\t{sha256}")
        (licenses / "Packages.tsv").write_text(
            "\n".join(rows) + "\n", encoding="utf-8"
        )

    def sign(self, identity):
        timestamp = ["--timestamp"] if identity != "-" else []
        for path in self.objects.values():
            if path.is_relative_to(self.frameworks):
                run("codesign", "--force", "--sign", identity, *timestamp, path)
        options = ["--options", "runtime"] if identity != "-" else []
        run("codesign", "--force", "--sign", identity, *timestamp, *options, self.app)
        run("codesign", "--verify", "--deep", "--strict", self.app)


def sdk_version(sdk_root):
    settings = Path(sdk_root) / "SDKSettings.json"
    if settings.is_file():
        return json.loads(settings.read_text(encoding="utf-8")).get("Version", "")
    plist = Path(sdk_root) / "SDKSettings.plist"
    if plist.is_file():
        return plistlib.loads(plist.read_bytes()).get("Version", "")
    return ""


def toolchain_stamp(env):
    sdk = env["SDKROOT"]
    compiler = read(env["CC"], "--version", env=env)
    return f"{sdk}\n{sdk_version(sdk)}\n{compiler}\n"


def configure_dev(source, build_dir, prefix, env):
    stamp_path = build_dir / ".gchat-dev"
    stamp = f"{source}\n{prefix}\n{toolchain_stamp(env)}"
    flags = []
    if stamp_path.is_file():
        if stamp_path.read_text(encoding="utf-8") != stamp:
            flags = ["--wipe"]
        elif (prefix / ".gchat-ready").stat().st_mtime_ns > stamp_path.stat().st_mtime_ns:
            # Rebuilding a patched library can change its pkg-config metadata.
            flags = ["--reconfigure", "--clearcache"]
        elif (build_dir / "build.ninja").is_file():
            return
    elif build_dir.exists() and any(build_dir.iterdir()):
        raise ValueError(f"Not a gchat development build: {build_dir}")
    run("meson", "setup", *flags, str(build_dir), str(source),
        "--buildtype=debug", "-Db_lto=false", "--wrap-mode=nofallback", env=env)
    stamp_path.write_text(stamp, encoding="utf-8")


def build_dev(source, output, cache, deployment_target):
    prefix, _, env = recipes.ensure_prefix(cache, deployment_target)
    # Keep the DMG libraries optimized, but let Meson build gchat at -O0.
    env = dict(env, CFLAGS=env["CFLAGS"].replace(" -Oz ", " "))
    build_dir = output / "macos-arm64-dev"
    configure_dev(source, build_dir, prefix, env)
    run("meson", "compile", "-C", str(build_dir), env=env)
    print(f"Run {build_dir / 'gchat'}")


def build_gchat(source, build_dir, env, run_tests):
    stamp = toolchain_stamp(env)
    stamp_path = build_dir / ".gchat-toolchain"
    if ((build_dir / "build.ninja").exists() and
            stamp_path.is_file() and
            stamp_path.read_text(encoding="utf-8") == stamp):
        run("meson", "setup", "--reconfigure", "--clearcache", str(build_dir), str(source),
            "--buildtype=release", "-Db_lto=true", env=env)
    else:
        if build_dir.exists():
            shutil.rmtree(build_dir)
        run("meson", "setup", str(build_dir), str(source),
            "--buildtype=release", "-Db_lto=true", env=env)
        stamp_path.write_text(stamp, encoding="utf-8")
    run("meson", "compile", "-C", str(build_dir), env=env)
    if run_tests:
        run("meson", "test", "-C", str(build_dir), "--print-errorlogs",
            env=dict(env, GCHAT_TEST_BUNDLED_GTK="1"))
    binary = build_dir / "gchat"
    info = build_dir / "gchat-Info.plist"
    catalogs = sorted((build_dir / "po").glob("*/LC_MESSAGES/*.mo"))
    return binary, info, catalogs


def create_dmg(payload, dmg):
    probe = subprocess.run(
        ("diskutil", "image", "create", "from", "--help"),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    if probe.returncode == 0:
        run("diskutil", "image", "create", "from", "--volumeName", "gchat",
            "--format", "ULMO", payload, dmg)
    else:
        run("hdiutil", "create", "-srcfolder", payload, "-volname", "gchat",
            "-fs", "HFS+", "-format", "ULMO", dmg)


def package(source, output, cache, deployment_target, run_tests):
    identity = os.environ.get("GCHAT_CODESIGN_IDENTITY") or "-"
    notary_profile = os.environ.get("GCHAT_NOTARY_PROFILE")
    if notary_profile and identity == "-":
        raise ValueError("Notarization requires a Developer ID Application identity")

    prefix, target_root, env = recipes.ensure_prefix(cache, deployment_target)
    binary, info_path, catalogs = build_gchat(
        source, target_root / "gchat-build", env, run_tests
    )
    icon = source / "assets/gchat.svg"
    license_file = source / "COPYING"
    output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="gchat-dmg-", dir=output) as tmp:
        work = Path(tmp)
        app = assemble_app(work, binary, info_path, icon, catalogs, prefix, env)
        payload = app.parent
        runtime = Runtime(app, binary, prefix, deployment_target)
        runtime.install_data(catalogs)
        info = runtime.install()
        runtime.install_licenses(license_file)
        runtime.sign(identity)
        (payload / "Applications").symlink_to("/Applications")

        version = info["CFBundleShortVersionString"]
        dmg = work / f"gchat-{version}-{ARCH}.dmg"
        create_dmg(payload, dmg)
        if identity != "-":
            run("codesign", "--sign", identity, "--timestamp", dmg)
        if notary_profile:
            result = json.loads(read(
                "xcrun", "notarytool", "submit", dmg, "--keychain-profile",
                notary_profile, "--wait", "--output-format", "json",
            ))
            if result.get("status") != "Accepted":
                raise ValueError(f"Notarization failed: {json.dumps(result)}")
            run("xcrun", "stapler", "staple", dmg)
            run("xcrun", "stapler", "validate", dmg)
        run("hdiutil", "verify", dmg)
        final = dmg.replace(output / dmg.name)
        size_mib = final.stat().st_size / 1024 / 1024
        print(
            f"Created {final} ({size_mib:.2f} MiB, "
            f"macOS {info['LSMinimumSystemVersion']} or later)"
        )


def parse_args(argv):
    parser = argparse.ArgumentParser(
        description="Build isolated macOS arm64 dependencies and package gchat DMG."
    )
    parser.add_argument(
        "--source", type=Path, default=REPO,
        help="Path to the gchat source repository",
    )
    parser.add_argument(
        "--output", type=Path, default=REPO / "build",
        help="Output directory for the DMG or the macOS development build",
    )
    parser.add_argument(
        "--cache", type=Path,
        default=Path(os.environ.get("GCHAT_MACOS_CACHE") or (REPO / ".cache/macos")),
        help="Cache directory for downloaded sources and isolated build prefix",
    )
    parser.add_argument(
        "--deployment-target",
        default=(os.environ.get("GCHAT_MACOS_DEPLOYMENT_TARGET")
                 or recipes.DEFAULT_DEPLOYMENT_TARGET),
        help=f"Minimum macOS version (default: {recipes.DEFAULT_DEPLOYMENT_TARGET})",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--dev", action="store_true",
        help="Build a debug executable under OUTPUT/macos-arm64-dev without packaging a DMG",
    )
    mode.add_argument(
        "--skip-tests", action="store_true",
        help="Skip running meson test on the isolated build",
    )
    return parser.parse_args(argv)


if __name__ == "__main__":
    args = parse_args(sys.argv[1:])
    try:
        paths = (args.source.resolve(), args.output.resolve(), args.cache.resolve())
        if args.dev:
            build_dev(*paths, args.deployment_target)
        else:
            package(*paths, args.deployment_target, not args.skip_tests)
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"macOS build failed: {error}")
