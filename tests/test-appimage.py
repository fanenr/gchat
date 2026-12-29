#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

from io import StringIO
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'packaging'))
import deps
from linux import appimage, recipes


class AppImageTest(unittest.TestCase):
    def test_recipe_coverage(self):
        self.assertEqual(set(recipes.RECIPES), {pin[0] for pin in deps.manifest.APPIMAGE})

    def test_cache_directory_tracks_package_set_not_versions(self):
        key = recipes.cache_key()
        with patch.object(deps.manifest, 'DMG', ()):
            self.assertEqual(recipes.cache_key(), key)
        with patch.object(deps.manifest, 'APPIMAGE', ()):
            self.assertNotEqual(recipes.cache_key(), key)
        packages = list(deps.manifest.APPIMAGE)
        packages[0] = (packages[0][0], '2', 'https://example/new.tar.gz', 'a' * 64)
        with patch.object(deps.manifest, 'APPIMAGE', packages):
            self.assertEqual(recipes.cache_key(), key)
        with patch.dict(recipes.SHARED, {'glib': ('meson',)}):
            self.assertEqual(recipes.cache_key(), key)
        with tempfile.TemporaryDirectory() as tmp:
            patches = Path(tmp) / 'patches'
            (patches / 'gtk4').mkdir(parents=True)
            (patches / 'gtk4/01-test.patch').write_text('v1\n', encoding='utf-8')
            with patch.object(deps, 'PATCHES', patches):
                self.assertEqual(recipes.cache_key(), key)

    def test_gtk_release_options(self):
        env = {'CFLAGS': '-Oz -fstack-protector-strong', 'CXXFLAGS': '-Oz'}
        with patch.object(recipes.subprocess, 'run') as run:
            for name in ('gtk4', 'libadwaita'):
                recipes.build_package(name, Path('src'), Path('prefix'), Path('sdk'),
                                      env, 2, StringIO())
        gtk, adwaita = [call for call in run.call_args_list
                        if call.args[0][:2] == ('meson', 'setup')]
        for call in (gtk, adwaita):
            self.assertEqual(call.kwargs['env']['CFLAGS'], '-Oz -fstack-protector-strong')
            self.assertIn('-Doptimization=s', call.args[0])
            self.assertIn('-Ddebug=false', call.args[0])
            self.assertIn('-Db_lto=true', call.args[0])

    def test_prefix_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            prefix = Path(tmp).resolve() / 'prefix'
            lib = prefix / 'lib64'
            lib.mkdir(parents=True)
            (lib / 'good.so.1').touch()
            (lib / 'good.so').symlink_to('good.so.1')
            outside = prefix.parent / 'host.so'
            outside.touch()
            (lib / 'bad.so').symlink_to(outside)
            self.assertEqual(appimage.library(prefix, 'good.so'), lib / 'good.so.1')
            for name in ('bad.so', str(outside), '../../host.so', 'missing.so'):
                with self.assertRaises(ValueError):
                    appimage.library(prefix, name)

    def test_glibc_imports(self):
        symbols = '''
            1: 0 0 FUNC GLOBAL DEFAULT UND a@GLIBC_2.9 (2)
            2: 0 0 FUNC GLOBAL DEFAULT UND b@GLIBC_2.34 (3)
            3: 0 0 FUNC GLOBAL DEFAULT  12 c@@GLIBC_2.39
        '''
        self.assertEqual(appimage.glibc_requirement(symbols), (2, 34))

    def test_reject_new_glibc(self):
        with patch.object(appimage.subprocess, 'run'), patch.object(
            appimage, 'output', side_effect=['libc.so.6\n', ' UND a@GLIBC_2.38 (2)']
        ):
            with self.assertRaisesRegex(ValueError, 'GLIBC_2.38'):
                appimage.relocate(Path('/prefix'), Path('/lib'), [Path('/bin/gchat')])

    def test_stage_library_locales(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            prefix = root / 'prefix'
            share = root / 'AppDir/usr/share'
            (share / 'locale/zh_CN/LC_MESSAGES').mkdir(parents=True)
            (share / 'locale/zh_CN/LC_MESSAGES/gchat.mo').write_bytes(b'gchat')
            for lang in ('zh_CN', 'fr'):
                src = prefix / 'share/locale' / lang / 'LC_MESSAGES'
                src.mkdir(parents=True)
                for name in ('glib20.mo', 'gtk40.mo', 'libadwaita.mo', 'gtksourceview-5.mo', 'extra.mo'):
                    (src / name).write_bytes(f'{lang}:{name}'.encode())

            appimage.stage_library_locales(prefix, share)

            zh_files = sorted(p.name for p in (share / 'locale/zh_CN/LC_MESSAGES').iterdir())
            self.assertEqual(
                zh_files,
                ['gchat.mo', 'glib20.mo', 'gtk40.mo', 'gtksourceview-5.mo', 'libadwaita.mo'],
            )
            self.assertFalse((share / 'locale/fr').exists())


if __name__ == '__main__':
    unittest.main()
