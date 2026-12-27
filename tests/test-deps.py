#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

import hashlib
from io import BytesIO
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
from macos import recipes as macos


class NativeSourcesTest(unittest.TestCase):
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
        stable = {"gtk4": "4.26.0", "pango": "1.59.1", "gtksourceview5": "5.22.1"}
        jobs = check_deps.build_jobs("shared", set(stable))
        self.assertEqual(len(jobs), len(stable))
        for item, checker in jobs:
            with self.subTest(package=item.name):
                self.assertRegex(item.current_url, r"/archive/[0-9a-f]{40}\.tar\.gz$")
                with patch.object(check_deps.subprocess, "check_output") as remote:
                    result = check_deps.run_check(item, checker, False)
                    remote.assert_not_called()
                    self.assertEqual(result.status, "PINNED")
                    branch = "master" if item.name == "gtksourceview5" else "main"
                    remote.return_value = (
                        f"abcdef123456\trefs/heads/{branch}\n"
                        "abc\trefs/tags/4.26.0\nabc\trefs/tags/4.27.0\n"
                        "abc\trefs/tags/5.22.1\nabc\trefs/tags/5.23.0\n"
                        "def\trefs/tags/1.59.1\n"
                    )
                    result = check_deps.run_check(item, checker, True)
                    self.assertIn(f"refs/heads/{branch}", remote.call_args.args[0])
                self.assertEqual(result.status, "PINNED")
                self.assertFalse(result.updatable)
                self.assertIn("abcdef1234", result.note)
                self.assertEqual(result.latest, stable[item.name])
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

    def test_resume_only_completed_packages(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            packages = []
            for name in ("first", "second"):
                archive = work / f"{name}.tar"
                with tarfile.open(archive, "w") as tar:
                    license_file = tarfile.TarInfo(f"{name}/LICENSE")
                    license_file.size = len(name)
                    tar.addfile(license_file, BytesIO(name.encode()))
                packages.append((name, "1", archive.as_uri(), deps.sha256_file(archive)))

            built = []

            def build(name, source, log):
                built.append(name)
                if built == ["first", "second"]:
                    raise RuntimeError("interrupted")

            with self.assertRaisesRegex(RuntimeError, "interrupted"):
                deps.build_all(work, packages, build, work)
            deps.build_all(work, packages, build, work)
            deps.build_all(work, packages, build, work)
            self.assertEqual(built, ["first", "second", "second"])
            for name in ("first", "second"):
                license_file = work / "prefix/share/gchat-licenses" / name / "1/LICENSE"
                self.assertEqual(license_file.read_text(), name)

    def test_patch_invalidates_package_and_following(self):
        packages = (
            ("foo", "1", "https://example/foo.tar.xz", "0"),
            ("bar", "1", "https://example/bar.tar.xz", "0"),
            ("baz", "1", "https://example/baz.tar.xz", "0"),
            ("qux", "1", "https://example/qux.tar.xz", "0"),
        )
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp) / "work"
            patches = Path(tmp) / "patches"
            (patches / "bar").mkdir(parents=True)
            (patches / "bar/README.md").write_text("Notes\n", encoding="utf-8")
            bar_patch = patches / "bar/02-second.patch"
            bar_patch.write_text("v1\n", encoding="utf-8")
            built = []
            patched = []

            def fake_extract(_archive, dest):
                dest.mkdir(parents=True, exist_ok=True)
                return dest

            def run_build(fail_on=None):
                built.clear()
                patched.clear()

                def build(name, _source, _log):
                    built.append(name)
                    if name == fail_on:
                        raise deps.subprocess.CalledProcessError(1, name)

                def fake_run(cmd, **_kwargs):
                    patched.append(Path(cmd[-1]).name)

                with patch.object(deps, "PATCHES", patches), \
                        patch.object(deps, "fetch_all",
                                     side_effect=lambda pkgs, _dl: {p[0]: Path(p[0]) for p in pkgs}), \
                        patch.object(deps, "extract", side_effect=fake_extract), \
                        patch.object(deps, "copy_licenses"), \
                        patch.object(deps.subprocess, "run", side_effect=fake_run):
                    deps.build_all(work, packages, build)

            run_build()
            self.assertEqual(built, ["foo", "bar", "baz", "qux"])
            self.assertEqual(patched, ["02-second.patch"])

            run_build()
            self.assertEqual(built, [])

            (patches / "bar/01-first.patch").write_text("first\n", encoding="utf-8")
            run_build()
            self.assertEqual(built, ["bar", "baz", "qux"])
            self.assertEqual(patched, ["01-first.patch", "02-second.patch"])

            bar_patch.write_text("v2\n", encoding="utf-8")
            with self.assertRaises(RuntimeError):
                run_build(fail_on="baz")
            self.assertEqual(built, ["bar", "baz"])

            run_build()
            self.assertEqual(built, ["baz", "qux"])

            bar_patch.unlink()
            run_build()
            self.assertEqual(built, ["bar", "baz", "qux"])
            self.assertEqual(patched, ["01-first.patch"])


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
