#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build and test gchat against a source-built runtime and package an x86_64 AppImage."""

import argparse
import json
import os
from pathlib import Path
import platform
import re
from shlex import quote
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE.parent))

import deps
from linux import recipes

APP_ID = 'io.github.fanenr.gchat'
CACHE = deps.CACHE / 'appimage'
SYSTEM = {
    'libc.so.6', 'libm.so.6', 'libresolv.so.2', 'libpthread.so.0',
    'libdl.so.2', 'librt.so.1', 'ld-linux-x86-64.so.2',
}
GLIBC_LIMIT = (2, 34)


def output(*args):
    return subprocess.check_output(args, text=True, stderr=subprocess.STDOUT,
                                   env=dict(os.environ, LC_ALL='C'))


def library(prefix, name):
    if Path(name).name != name:
        raise ValueError(f'Non-relocatable dependency: {name}')
    for directory in ('lib', 'lib64'):
        path = (prefix / directory / name).resolve()
        if path.is_file() and prefix in path.parents:
            return path
    raise ValueError(f'Not built in the source prefix: {name}')


def glibc_requirement(symbols):
    versions = [tuple(map(int, version.split('.')))
                for line in symbols.splitlines() if ' UND ' in line
                for version in re.findall(r'@GLIBC_([0-9.]+)', line)]
    return max(versions, default=(0, 0))


def relocate(prefix, lib, roots):
    queue = list(roots)
    copied = set()
    highest = (0, 0)
    while queue:
        obj = queue.pop()
        for name in output('patchelf', '--print-needed', obj).splitlines():
            if name in SYSTEM or name in copied:
                continue
            src = library(prefix, name)
            shutil.copy2(src, lib / name)
            copied.add(name)
            queue.append(lib / name)
        subprocess.run(['strip', '--strip-unneeded', obj], check=True)
        rpath = '$ORIGIN/' + os.path.relpath(lib, obj.parent)
        subprocess.run(['patchelf', '--set-rpath', rpath, obj], check=True)
        required = glibc_requirement(output('readelf', '--dyn-syms', '--wide', obj))
        if required > GLIBC_LIMIT:
            raise ValueError(f'{obj.name} needs GLIBC_{".".join(map(str, required))}')
        highest = max(highest, required)

    for root in roots:
        for line in output('ldd', '-r', root).splitlines():
            if 'not found' in line or 'undefined symbol' in line:
                raise ValueError(line)
            if ' => ' in line:
                name, target = line.strip().split(' => ', 1)
                if name not in SYSTEM and Path(target.rsplit(' (', 1)[0]).resolve() != lib / name:
                    raise ValueError(f'Unexpected library: {line}')
    print(f'{len(copied)} shared libraries plus GIO TLS; highest GLIBC import: '
          f'{".".join(map(str, highest))}')


def stage_library_locales(prefix, share):
    locale = share / 'locale'
    languages = {path.parent.parent.name for path in locale.glob('*/LC_MESSAGES/gchat.mo')}
    domains = ('glib20.mo', 'gtk40.mo', 'libadwaita.mo', 'gtksourceview-5.mo')
    for language in sorted(languages):
        relative = Path(language) / 'LC_MESSAGES'
        destination = locale / relative
        for domain in domains:
            source = prefix / 'share/locale' / relative / domain
            if source.is_file():
                destination.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, destination / domain)


def stage(prefix, app, env):
    lib = app / 'usr/lib'
    share = app / 'usr/share'
    for subdir in ('icons/Adwaita', 'gtksourceview-5', 'xkeyboard-config-2'):
        shutil.copytree(prefix / 'share' / subdir, share / subdir, symlinks=True)
    stage_library_locales(prefix, share)
    schemas = share / 'glib-2.0/schemas'
    schemas.mkdir(parents=True)
    for schema in (prefix / 'share/glib-2.0/schemas').glob('org.gtk.gtk4.*.gschema.xml'):
        shutil.copy2(schema, schemas)
    subprocess.run(['glib-compile-schemas', '--strict', schemas], check=True, env=env)

    # The GIO backend is loaded dynamically, not via the program's DT_NEEDED.
    tls = lib / 'gio/modules/libgioopenssl.so'
    tls.parent.mkdir(parents=True)
    shutil.copy2(prefix / 'lib/gio/modules' / tls.name, tls)
    relocate(prefix, lib, [app / 'usr/bin/gchat', tls])
    subprocess.run(['gio-querymodules', tls.parent], check=True, env=env)

    licenses = share / 'licenses'
    with (licenses / 'sources.txt').open('w') as log:
        for name, _, url, digest in deps.manifest.APPIMAGE:
            print(name, digest, url, file=log)
    shutil.copytree(prefix / 'share/gchat-licenses', licenses / 'deps')

    shutil.copy2(HERE / 'AppRun', app / 'AppRun')
    (app / 'AppRun').chmod(0o755)
    desktop = f'{APP_ID}.desktop'
    icon = f'{APP_ID}.svg'
    (app / desktop).symlink_to(f'usr/share/applications/{desktop}')
    (app / icon).symlink_to(f'usr/share/icons/hicolor/scalable/apps/{icon}')
    # appimagetool looks for the older AppStream filename.
    meta = share / 'metainfo'
    (meta / f'{APP_ID}.metainfo.xml').rename(meta / f'{APP_ID}.appdata.xml')


def build_gchat(build, app, env, jobs):
    # Use the toolchain's -Oz rather than Meson's minsize default (-Os).
    setup = ['meson', 'setup', build, ROOT, '--prefix=/usr', '--buildtype=plain',
             '-Ddebug=false', '-Dappimage=true', '-Db_lto=true', '--wrap-mode=nofallback']
    if (build / 'build.ninja').exists():
        setup.extend(('--reconfigure', '--clearcache'))
    subprocess.run(setup, check=True, env=env)
    subprocess.run(['meson', 'compile', '-C', build, '-j', str(jobs)], check=True, env=env)
    subprocess.run(['meson', 'test', '-C', build, '--print-errorlogs'], check=True,
                   env=dict(env, GCHAT_TEST_BUNDLED_GTK='1'))
    subprocess.run(['meson', 'install', '-C', build, '--destdir', app], check=True, env=env)
    info = subprocess.check_output(['meson', 'introspect', build, '--projectinfo'], env=env)
    return json.loads(info)['version']


def runtime_env(prefix):
    return dict(XKB_CONFIG_ROOT=str(prefix / 'share/xkeyboard-config-2'),
                GIO_MODULE_DIR=str(prefix / 'lib/gio/modules'),
                FONTCONFIG_FILE='/etc/fonts/fonts.conf', FONTCONFIG_PATH='/etc/fonts')


def build_dev(destination, prefix, env, jobs):
    build = destination / 'linux-appimage-dev'
    build.mkdir(parents=True, exist_ok=True)
    stamp = build / '.gchat-dev'
    identity = f"{ROOT}\n{prefix}\n{env['CC']}\n"
    flags = []
    if stamp.is_file():
        if stamp.read_text() != identity:
            flags = ['--wipe']
        elif (prefix / '.gchat-ready').stat().st_mtime_ns > stamp.stat().st_mtime_ns:
            flags = ['--reconfigure', '--clearcache']
    elif any(build.iterdir()):
        raise ValueError(f'Not a gchat development build: {build}')

    env = env.copy()
    for key in ('CFLAGS', 'CXXFLAGS'):
        env[key] = ' '.join(flag for flag in env[key].split() if flag != '-Oz')
    if flags or not (build / 'build.ninja').exists():
        subprocess.run(['meson', 'setup', *flags, build, ROOT, '--buildtype=debug',
                        '-Db_lto=false', '--wrap-mode=nofallback'], check=True, env=env)
        stamp.write_text(identity)
    subprocess.run(['meson', 'compile', '-C', build, '-j', str(jobs)], check=True, env=env)
    exports = [f'export {key}={quote(value)}' for key, value in runtime_env(prefix).items()]
    share = quote(str(prefix / 'share'))
    exports.append(f'export XDG_DATA_DIRS={share}:"${{XDG_DATA_DIRS:-/usr/local/share:/usr/share}}"')
    binary = quote(str(build / 'gchat'))
    launcher = build / 'run'
    launcher.write_text('\n'.join([
        '#!/bin/sh', 'set -eu', *exports,
        'if [ "${1:-}" = --gdb ]; then', '  shift',
        f'  exec gdb --args {binary} "$@"', 'fi', f'exec {binary} "$@"', '',
    ]))
    launcher.chmod(0o755)
    print(f'Run: {quote(str(launcher))}')


def package(destination, jobs, tool, work, env):
    prefix = work / 'prefix'
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='stage.', dir=destination) as temporary:
        app = Path(temporary) / 'AppDir'
        version = build_gchat(work / 'build', app, env, jobs)
        stage(prefix, app, env)
        image = app.parent / f'gchat-{version}-x86_64.AppImage'
        command = [tool, '--no-appstream', '--comp', 'zstd', '--mksquashfs-opt=-b',
                   '--mksquashfs-opt=1M', '--mksquashfs-opt=-Xcompression-level',
                   '--mksquashfs-opt=19']
        runtime = os.environ.get('APPIMAGE_RUNTIME_FILE')
        if runtime:
            command.extend(['--runtime-file', runtime])
        subprocess.run([*command, app, image], check=True, env=dict(os.environ, ARCH='x86_64'))
        final = image.replace(destination / image.name)
        print(f'{deps.sha256_file(final)}  {final}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dev', action='store_true',
                        help='Build a debug executable against the patched prefix without packaging')
    parser.add_argument('--output', type=Path)
    parser.add_argument('-j', '--jobs', type=int, default=os.environ.get('JOBS') or 8)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('jobs must be positive')
    if sys.platform != 'linux' or platform.machine() != 'x86_64':
        parser.error('AppImage builds require x86_64 Linux')
    if any(c.isspace() for c in str(ROOT)):
        parser.error('Use a checkout without whitespace in its path for Autotools builds')

    import fcntl

    home = Path.home()
    os.environ['PATH'] += f':{home}/.pixi/bin:{home}/.local/bin'
    os.environ.pop('LD_LIBRARY_PATH', None)
    tool = os.environ.get('APPIMAGETOOL') or 'appimagetool'
    tools = [os.environ.get('PIXI') or 'pixi', 'curl', 'patch', 'make', 'meson',
             'ninja', 'cmake', 'pkg-config', 'blueprint-compiler', 'msgfmt', 'perl',
             'bison', 'gperf', 'nasm']
    if not args.dev:
        tools.extend([tool, 'patchelf', 'strip', 'readelf', 'ldd'])
    missing = [name for name in tools if not shutil.which(name)]
    if missing:
        parser.error('Missing build tools: ' + ', '.join(missing))
    subprocess.run(['pkg-config', '--print-errors', '--exists', 'libdrm', 'shared-mime-info'],
                   check=True)
    for header in ('EGL/eglplatform.h', 'KHR/khrplatform.h'):
        if not (Path('/usr/include') / header).is_file():
            parser.error(f'Missing graphics header: {header}')

    CACHE.mkdir(parents=True, exist_ok=True)
    with (CACHE / 'build.lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            parser.error('Another AppImage build is running')
        work, env = recipes.ensure_prefix(CACHE, os.environ.copy(), args.jobs)
        prefix = work / 'prefix'
        env.update(runtime_env(prefix))
        if args.dev:
            build_dev((args.output or ROOT / 'build').resolve(), prefix, env, args.jobs)
        else:
            package((args.output or ROOT / 'build-appimage').resolve(), args.jobs, tool, work, env)


if __name__ == '__main__':
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f'AppImage build failed: {error}')
