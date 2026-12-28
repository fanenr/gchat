#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

import hashlib
from io import BytesIO
import os
from pathlib import Path
import runpy
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "packaging"))
import deps
from deps import check as check_deps, options
from linux import recipes as linux
from macos import dmg, recipes as macos


class NativeSourcesTest(unittest.TestCase):
    def test_macos_dev_build_reuses_prefix_and_refreshes_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            prefix = root / "prefix"
            prefix.mkdir()
            ready = prefix / ".gchat-ready"
            ready.touch()
            build = root / "macos-arm64-dev"
            build.mkdir()
            env = {"CFLAGS": "-arch arm64 -Oz -I/prefix/include"}
            with patch.object(macos, "ensure_prefix", return_value=(prefix, root, env)), \
                    patch.object(dmg, "toolchain_stamp", return_value="sdk") as stamp, \
                    patch.object(dmg, "run") as run, patch("builtins.print"):
                def compile_dev():
                    run.reset_mock()
                    dmg.build_dev(root, root, root, "13.0")
                    self.assertEqual(run.call_args.args, ("meson", "compile", "-C", str(build)))
                    return run.call_args_list[:-1]

                setup, = compile_dev()
                self.assertIn("--buildtype=debug", setup.args)
                self.assertNotIn("-Oz", setup.kwargs["env"]["CFLAGS"])
                (build / "build.ninja").touch()
                self.assertEqual(compile_dev(), [])
                os.utime(build / ".gchat-dev", (1, 1))
                setup, = compile_dev()
                self.assertIn("--clearcache", setup.args)
                stamp.return_value = "new sdk"
                setup, = compile_dev()
                self.assertIn("--wipe", setup.args)

    def test_shared_build_options(self):
        self.assertEqual(set(options.SHARED), {pin[0] for pin in deps.manifest.SHARED})
        self.assertLessEqual(macos.PLATFORM_OPTIONS.keys(), options.SHARED.keys())
        for name, shared in options.SHARED.items():
            self.assertEqual(linux.RECIPES[name][:len(shared)], shared)
            for recipe in (linux.RECIPES[name], shared + macos.PLATFORM_OPTIONS.get(name, ())):
                keys = [flag.split('=', 1)[0] for flag in recipe[1:]]
                self.assertEqual(len(keys), len(set(keys)), name)
        self.assertIn('-Dx11-backend=false', macos.PLATFORM_OPTIONS['gtk4'])
        self.assertIn('-Dx11-backend=true', linux.RECIPES['gtk4'])
        self.assertIn('-Dwayland-backend=true', linux.RECIPES['gtk4'])

    def test_target_selection(self):
        manifest = deps.manifest
        self.assertEqual(set(manifest.DMG) & set(manifest.APPIMAGE), set(manifest.SHARED))
        for target, packages in [("macos", manifest.DMG), ("appimage", manifest.APPIMAGE)]:
            jobs = check_deps.build_jobs(target, set())
            self.assertCountEqual([item.name for item, _ in jobs], [p[0] for p in packages])
            self.assertEqual(len(packages), len({p[0] for p in packages}))
            self.assertEqual(len(packages), len({Path(p[2]).name for p in packages}))
            for _, _, url, digest in packages:
                self.assertRegex(digest, "^[a-f0-9]{64}$")
                self.assertTrue(url.startswith("https://"))
        jobs = check_deps.build_jobs("all", {"gtk4"})
        self.assertEqual([item.target for item, _ in jobs], ["shared"])
        self.assertFalse(check_deps.build_jobs("appimage", {"gettext", "ca-certificates"}))
        self.assertFalse(check_deps.build_jobs("macos", {"sqlite"}))

    def test_linux_only_pin_is_manual(self):
        [(item, checker)] = check_deps.build_jobs("appimage", {"sqlite"})
        result = check_deps.run_check(item, checker, False)
        self.assertEqual(result.status, "MANUAL")
        self.assertFalse(result.updatable)

    def test_flatpak_manifest_is_found(self):
        jobs = check_deps.build_jobs("flatpak", set())
        self.assertCountEqual([item.name for item, _ in jobs], ["gnome-runtime", "md4c"])

    def test_snapshots_are_not_automatic_updates(self):
        snapshots = {
            "glib-networking": ("master", "2.90.1"),
            "gtk4": ("main", "4.26.0"),
            "pango": ("main", "1.59.1"),
            "gtksourceview5": ("master", "5.22.1"),
        }
        jobs = check_deps.build_jobs("shared", set(snapshots))
        self.assertEqual(len(jobs), len(snapshots))
        for item, checker in jobs:
            with self.subTest(package=item.name):
                self.assertRegex(item.current_url, r"/archive/[0-9a-f]{40}\.tar\.gz$")
                with patch.object(check_deps.subprocess, "check_output") as remote:
                    result = check_deps.run_check(item, checker, False)
                    remote.assert_not_called()
                    self.assertEqual(result.status, "PINNED")
                    branch, stable = snapshots[item.name]
                    remote.return_value = (
                        f"abcdef123456\trefs/heads/{branch}\n"
                        "abc\trefs/tags/2.90.1\nabc\trefs/tags/2.91.0\n"
                        "abc\trefs/tags/4.26.0\nabc\trefs/tags/4.27.0\n"
                        "abc\trefs/tags/5.22.1\nabc\trefs/tags/5.23.0\n"
                        "def\trefs/tags/1.59.1\n"
                    )
                    result = check_deps.run_check(item, checker, True)
                    self.assertIn(f"refs/heads/{branch}", remote.call_args.args[0])
                self.assertEqual(result.status, "PINNED")
                self.assertFalse(result.updatable)
                self.assertIn("abcdef1234", result.note)
                self.assertEqual(result.latest, stable)
                with self.assertRaises(ValueError):
                    check_deps.update_manifest(check_deps.MANIFEST, [(item, "a" * 64)], True)

    def test_shared_update_reaches_both_targets(self):
        [(item, _)] = check_deps.build_jobs("appimage", {"glib"})
        item.latest = "2.99.1"
        item.latest_url = "https://example.org/glib-2.99.1.tar.xz"
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "manifest.py"
            original = check_deps.MANIFEST.read_text()
            path.write_text(original)
            updates = [(item, "a" * 64)]
            check_deps.update_manifest(path, updates, dry_run=True)
            self.assertEqual(path.read_text(), original)
            check_deps.update_manifest(path, updates, dry_run=False)
            changed = runpy.run_path(str(path))
            for target in ("DMG", "APPIMAGE"):
                self.assertIn((item.name, item.latest, item.latest_url, "a" * 64), changed[target])

    def test_cache_reuse_and_checksum_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            downloads = Path(tmp)
            digest = hashlib.sha256(b"archive").hexdigest()
            pin = ("example", "1", "https://example.org/example.tar.gz", digest)
            with patch.object(deps.subprocess, "run") as download:
                download.side_effect = lambda args, **kw: Path(args[-2]).write_bytes(b"archive")
                dest = deps.fetch_verified(pin, downloads)
                self.assertEqual(dest.read_bytes(), b"archive")
                self.assertEqual(deps.fetch_verified(pin, downloads), dest)
                download.assert_called_once()
                dest.write_bytes(b"corrupt")
                download.side_effect = lambda args, **kw: Path(args[-2]).write_bytes(b"bad")
                with self.assertRaisesRegex(ValueError, "SHA256 mismatch"):
                    deps.fetch_verified(pin, downloads)
                self.assertEqual(dest.read_bytes(), b"corrupt")

    def test_native_dependency_graphs(self):
        linux_pins = {pin[0]: pin for pin in deps.manifest.APPIMAGE}
        for packages, graph in (
            (deps.manifest.MACOS_PACKAGES, deps.graph.MACOS),
            ([linux_pins[name] for name in linux.RECIPES], deps.graph.LINUX),
        ):
            initial = deps.package_stamps(packages, graph)
            self.assertEqual(initial.keys(), graph.keys())
            for name, expected in (
                ("gtksourceview5", {"gtksourceview5"}),
                ("gtk4", {"gtk4", "libadwaita", "gtksourceview5"}),
                ("cairo", {"cairo", "pango", "gtk4", "libadwaita", "gtksourceview5"}),
                ("openssl", {"openssl", "glib-networking"}),
            ):
                with self.subTest(package=name, count=len(packages)):
                    changed = [(name, "new", *p[2:]) if p[0] == name else p for p in packages]
                    self.assertEqual(deps.runtime_key(packages), deps.runtime_key(changed))
                    stamps = deps.package_stamps(changed, graph)
                    self.assertEqual({k for k in stamps if initial[k] != stamps[k]}, expected)
            with patch.dict(options.SHARED, {"libsass": ("sass", "changed")}):
                stamps = deps.package_stamps(packages, graph)
                self.assertEqual({k for k in stamps if initial[k] != stamps[k]},
                                 {"libsass", "sassc", "gtk4", "libadwaita", "gtksourceview5"})

    def test_invalid_dependency_graph(self):
        with self.assertRaisesRegex(ValueError, "earlier packages"):
            deps.package_stamps([("foo",), ("bar",)], {"foo": ("bar",), "bar": ()})
        with self.assertRaisesRegex(ValueError, "Missing dependency"):
            deps.package_stamps([("foo",)], {})

    def test_resume_only_completed_packages(self):
        graph = {"first": (), "second": ("first",)}
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            prefix = work / "prefix"
            pins = self.make_archives(work, graph)
            built = []

            def build(name, source, log):
                built.append(name)
                if name == "first":
                    (prefix / "library").write_text("first")
                    (prefix / "link").symlink_to("library")
                    return
                self.assertTrue((prefix / "link").is_symlink())
                self.assertEqual((prefix / "link").read_text(), "first")
                self.assertFalse((prefix / "partial").exists())
                if len(built) == 2:
                    (prefix / "partial").touch()
                    (prefix / "library").write_text("corrupted")
                    raise RuntimeError("interrupted")

            with self.assertRaisesRegex(RuntimeError, "interrupted"):
                deps.build_all(work, pins, build, requires=graph, downloads=work)
            deps.build_all(work, pins, build, requires=graph, downloads=work)
            self.assertEqual(built, ["first", "second", "second"])
            for name in graph:
                license_file = prefix / "share/gchat-licenses" / name / "1/LICENSE"
                self.assertEqual(license_file.read_text(), name + "\n")

    @staticmethod
    def make_archives(work, graph):
        pins = []
        for name in graph:
            archive = work / f"{name}.tar"
            with tarfile.open(archive, "w") as tar:
                license_file = tarfile.TarInfo(f"{name}/LICENSE")
                content = (name + "\n").encode()
                license_file.size = len(content)
                tar.addfile(license_file, BytesIO(content))
            pins.append((name, "1", archive.as_uri(), deps.sha256_file(archive)))
        return pins

    def test_upgrade_restores_clean_prefix(self):
        graph = {"base": (), "other": (), "consumer": ("base",)}
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            prefix = work / "prefix"
            pins = self.make_archives(work, graph)
            built = []

            def build(name, source, log):
                built.append(name)
                self.assertTrue((prefix / "sdk").exists())
                if name == "base":
                    self.assertFalse((prefix / "other").exists())
                    (prefix / version).touch()
                elif name == "consumer":
                    self.assertTrue((prefix / "other").exists())
                    self.assertTrue((prefix / version).exists())
                (prefix / name).touch()

            for version in ("v1", "v2"):
                pins[0] = ("base", version, *pins[0][2:])
                deps.build_all(work, pins, build, requires=graph, downloads=work,
                               prepare=lambda dest: (dest / "sdk").touch())
            deps.build_all(work, pins, build, requires=graph, downloads=work,
                           prepare=lambda dest: self.fail("Recreated unchanged prefix"))

            self.assertEqual(built, ["base", "other", "consumer", "base", "consumer"])
            self.assertFalse((prefix / "v1").exists())
            licenses = prefix / "share/gchat-licenses/base"
            self.assertFalse((licenses / "v1").exists())
            self.assertTrue((licenses / "v2/LICENSE").exists())

    def test_interrupted_cache_copy_is_not_reused(self):
        graph = {"one": ()}
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            pins = self.make_archives(work, graph)
            built = []

            def build(name, source, log):
                built.append(name)

            with patch.object(deps.shutil, "copy2", side_effect=OSError("disk full")):
                with self.assertRaisesRegex(OSError, "disk full"):
                    deps.build_all(work, pins, build, requires=graph, downloads=work)
            deps.build_all(work, pins, build, requires=graph, downloads=work)
            self.assertEqual(built, ["one", "one"])
            self.assertEqual(len(list((work / "installed/one").iterdir())), 1)

    def test_patch_invalidates_only_consumers(self):
        graph = {"foo": (), "bar": ("foo",), "baz": ("bar",), "qux": ("foo",)}
        with tempfile.TemporaryDirectory() as tmp, patch.object(deps, "PATCHES", Path(tmp) / "patches"):
            work = Path(tmp)
            pins = self.make_archives(work, graph)
            patches = deps.PATCHES / "bar"
            patches.mkdir(parents=True)
            built = []

            def build(name, source, log):
                built.append(name)

            def run_build(expected, content):
                built.clear()
                deps.build_all(work, pins, build, requires=graph, downloads=work)
                self.assertEqual(built, expected)
                license_file = work / "prefix/share/gchat-licenses/bar/1/LICENSE"
                self.assertEqual(license_file.read_text(), content + "\n")

            def write_patch(name, old, new):
                (patches / name).write_text(
                    f"--- a/LICENSE\n+++ b/LICENSE\n@@ -1 +1 @@\n-{old}\n+{new}\n")

            run_build(list(graph), "bar")
            (patches / "README.md").write_text("Notes\n")
            run_build([], "bar")
            write_patch("02-second.patch", "intermediate", "final")
            write_patch("01-first.patch", "bar", "intermediate")
            run_build(["bar", "baz"], "final")
            write_patch("02-second.patch", "intermediate", "changed")
            run_build(["bar", "baz"], "changed")
            (patches / "02-second.patch").unlink()
            run_build(["bar", "baz"], "intermediate")


class ParseExpectedSha256Test(unittest.TestCase):
    DIGEST = "a" * 64
    OTHER = "b" * 64

    def test_bare_digest(self) -> None:
        self.assertEqual(
            check_deps.parse_expected_sha256(f"{self.DIGEST.upper()}\n", "wanted.tar.gz"),
            self.DIGEST,
        )

    def test_matching_filename_single_and_multi_line(self) -> None:
        single = f"{self.DIGEST}  dir/wanted.tar.gz\n"
        self.assertEqual(
            check_deps.parse_expected_sha256(single, "wanted.tar.gz"),
            self.DIGEST,
        )
        multi = (
            f"{self.OTHER}  unrelated.tar.gz\n"
            f"{self.DIGEST} *wanted.tar.gz\n"
        )
        self.assertEqual(
            check_deps.parse_expected_sha256(multi, "wanted.tar.gz"),
            self.DIGEST,
        )

    def test_mismatching_filename_rejected_on_single_line(self) -> None:
        single = f"{self.DIGEST}  unrelated.tar.gz\n"
        self.assertIsNone(check_deps.parse_expected_sha256(single, "wanted.tar.gz"))


if __name__ == "__main__":
    unittest.main()
