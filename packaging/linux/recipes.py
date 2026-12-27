# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build an isolated x86_64 Linux runtime with the locked Pixi toolchain."""

from pathlib import Path
import shutil
import subprocess

import deps
from deps.options import SHARED

HERE = Path(__file__).resolve().parent
AUTOTOOLS = ('configure', '--libdir={prefix}/lib', '--disable-static', '--enable-shared')
XORG = (*AUTOTOOLS, '--disable-specs', '--without-xmlto', '--without-fop')

# Insertion order is the build order. Pins live in deps.manifest.
RECIPES = {
    'zlib': ('configure',),
    'libffi': (*AUTOTOOLS, '--disable-docs'),
    'libexpat': ('cmake', '-DEXPAT_BUILD_TOOLS=OFF', '-DEXPAT_BUILD_EXAMPLES=OFF',
        '-DEXPAT_BUILD_TESTS=OFF', '-DEXPAT_BUILD_DOCS=OFF'),
    'pcre2': SHARED['pcre2'],
    'glib': SHARED['glib'],
    'libpng': SHARED['libpng'],
    'jpeg-turbo': SHARED['jpeg-turbo'],
    'libfreetype': ('cmake', '-DFT_DISABLE_BZIP2=ON', '-DFT_DISABLE_BROTLI=ON',
        '-DFT_DISABLE_HARFBUZZ=ON'),
    'fontconfig': ('meson', '-Dtests=disabled', '-Ddoc=disabled', '-Dcache-build=disabled'),
    'pixman': SHARED['pixman'],
    'fribidi': SHARED['fribidi'],
    'libunistring': (*AUTOTOOLS, '--disable-nls'),
    'libidn2': (*AUTOTOOLS, '--disable-nls', '--with-libunistring-prefix={prefix}'),
    'libpsl': (*SHARED['libpsl'], '-Druntime=libidn2'),
    'libxml2': ('cmake', '-DLIBXML2_WITH_ICU=OFF', '-DLIBXML2_WITH_PROGRAMS=OFF',
        '-DLIBXML2_WITH_TESTS=OFF'),
    'sqlite': ('sqlite',),
    'md4c': SHARED['md4c'],
    'libnghttp2': SHARED['libnghttp2'],
    'openssl': SHARED['openssl'],
    'glib-networking': SHARED['glib-networking'],
    'libsoup': SHARED['libsoup'],
    'json-glib': SHARED['json-glib'],
    'xorg-xorgproto': ('meson',),
    'xorg-libxau': XORG,
    'xorg-libxdmcp': XORG,
    'libxcb': (*AUTOTOOLS, '--disable-devel-docs'),
    'xorg-libx11': (*XORG, '--disable-xf86bigfont'),
    'xorg-libxext': XORG,
    'xorg-libxfixes': XORG,
    'xorg-libxrender': XORG,
    'xorg-libxrandr': XORG,
    'xorg-libxcursor': XORG,
    'xorg-libxdamage': XORG,
    'xorg-libxi': XORG,
    'xorg-libxinerama': XORG,
    'libxkbcommon': ('meson', '-Denable-x11=false', '-Denable-docs=false',
        '-Denable-tools=false', '-Denable-wayland=false', '-Denable-xkbregistry=false',
        '-Dxkb-config-root=/usr/share/X11/xkb'),
    'wayland': ('meson', '-Ddocumentation=false', '-Dtests=false', '-Ddtd_validation=false',
        '-Dlibraries=true'),
    'xkeyboard-config': ('meson',),
    'libepoxy': (*SHARED['libepoxy'], '-Dglx=yes', '-Degl=yes', '-Dx11=true'),
    'cairo': (*SHARED['cairo'], '-Dfontconfig=enabled', '-Dfreetype=enabled', '-Dxlib=enabled'),
    'harfbuzz': (*SHARED['harfbuzz'], '-Dfreetype=enabled'),
    'pango': (*SHARED['pango'], '-Dfontconfig=enabled', '-Dfreetype=enabled'),
    'graphene': SHARED['graphene'],
    'gdk-pixbuf': SHARED['gdk-pixbuf'],
    'hicolor-icon-theme': SHARED['hicolor-icon-theme'],
    'adwaita-icon-theme': SHARED['adwaita-icon-theme'],
    'libsass': SHARED['libsass'],
    'sassc': SHARED['sassc'],
    'gtk4': (
        *SHARED['gtk4'], '-Db_lto_threads=5',
        '-Dx11-backend=true', '-Dwayland-backend=true', '-Dprint-cpdb=disabled',
    ),
    'libadwaita': SHARED['libadwaita'],
    'gtksourceview5': SHARED['gtksourceview5'],
}


def cache_key():
    return deps.runtime_key(deps.manifest.APPIMAGE, Path(__file__),
                            HERE / 'pixi.toml', HERE / 'pixi.lock')


def toolchain(cache, prefix, env):
    project = cache / 'sdk'
    project.mkdir(exist_ok=True)
    for name in ('pixi.toml', 'pixi.lock'):
        shutil.copy2(HERE / name, project / name)
    subprocess.run([env.get('PIXI') or 'pixi', 'install', '--locked',
                    '--manifest-path', project / 'pixi.toml'], check=True, env=env)
    sdk = project / '.pixi/envs/default'
    env = env.copy()
    for key in ('PKG_CONFIG_PATH', 'LD_LIBRARY_PATH', 'LIBRARY_PATH', 'CPATH',
                'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'PYTHONPATH'):
        env.pop(key, None)
    flags = '-Oz -fstack-protector-strong -ffunction-sections -fdata-sections'
    libs = f'{prefix}/lib:{prefix}/lib64'
    env.update(
        CC=str(sdk / 'bin/x86_64-conda-linux-gnu-cc'),
        CXX=str(sdk / 'bin/x86_64-conda-linux-gnu-g++'),
        PATH=f"{prefix}/bin:{env['PATH']}:{sdk}/bin",
        PKG_CONFIG_LIBDIR=(f'{prefix}/lib/pkgconfig:{prefix}/lib64/pkgconfig:'
                           f'{prefix}/share/pkgconfig:{sdk}/share/pkgconfig'),
        CFLAGS=flags, CXXFLAGS=flags, CPPFLAGS=f'-I{prefix}/include',
        LDFLAGS=(f'-L{prefix}/lib -L{prefix}/lib64 -Wl,-rpath,{libs} '
                 f'-Wl,-rpath-link,{libs} -Wl,--as-needed,--gc-sections'),
        CMAKE_PREFIX_PATH=str(prefix), XDG_DATA_DIRS=f'{prefix}/share:/usr/share',
    )
    return sdk, env


def prepare_prefix(prefix, env):
    for subdir in ('bin', 'lib', 'include', 'share/pkgconfig'):
        (prefix / subdir).mkdir(parents=True, exist_ok=True)

    # Import only graphics headers and build metadata, never host libraries.
    for pc in ('shared-mime-info', 'libdrm'):
        directory = subprocess.check_output(
            ['pkg-config', '--variable=pcfiledir', pc], text=True, env=env).strip()
        link = prefix / 'share/pkgconfig' / (pc + '.pc')
        link.symlink_to(Path(directory) / link.name)
    for headers in ('EGL', 'KHR'):
        shutil.copytree(Path('/usr/include') / headers, prefix / 'include' / headers)


def build_package(name, src, prefix, sdk, env, jobs, log):
    system, *options = RECIPES[name]
    options = [arg.format(prefix=prefix) for arg in options]
    if name == 'libxcb':
        # The xcb-proto generator is installed for the SDK's Python.
        env = dict(env, PYTHON=str(sdk / 'bin/python'))
        env['PYTHONPATH'] = subprocess.check_output(
            [env['PYTHON'], '-c', 'import pathlib,xcbgen; print(pathlib.Path(xcbgen.__file__).parents[1])'],
            env=env, text=True).strip()

    def run(*command):
        print('>>>', *command, file=log, flush=True)
        subprocess.run(command, cwd=src, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

    dest = f'--prefix={prefix}'
    parallel = f'-j{jobs}'
    if system == 'sass':
        deps.build_sass_tool(name, prefix, env, jobs, run)
    elif system == 'meson':
        # GTK selects release checks from Meson's optimization level. Keep 's';
        # GCC takes the final -Oz from CFLAGS/CXXFLAGS after Meson's -Os.
        run('meson', 'setup', 'b', dest, '--libdir=lib', '--wrap-mode=nodownload',
            '-Ddebug=false', '-Doptimization=s', f'-Dcmake_prefix_path={prefix}', *options)
        run('ninja', '-C', 'b', parallel)
        run('meson', 'install', '-C', 'b', '--no-rebuild')
    elif system == 'cmake':
        sysroot = subprocess.check_output([env['CC'], '-print-sysroot'], env=env, text=True).strip()
        run('cmake', '-S', '.', '-B', 'b', '-G', 'Ninja', f'-DCMAKE_INSTALL_PREFIX={prefix}',
            '-DCMAKE_INSTALL_LIBDIR=lib', '-DCMAKE_BUILD_TYPE=MinSizeRel', '-DBUILD_SHARED_LIBS=ON',
            f'-DCMAKE_FIND_ROOT_PATH={prefix};{sysroot}', '-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER',
            '-DCMAKE_C_FLAGS_MINSIZEREL=-Oz -DNDEBUG', '-DCMAKE_CXX_FLAGS_MINSIZEREL=-Oz -DNDEBUG',
            '-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY', '-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY',
            *options)
        run('cmake', '--build', 'b', parallel)
        run('cmake', '--install', 'b')
    elif system == 'configure':
        run('./configure', dest, *options)
        run('make', parallel)
        run('make', 'install')
    elif system == 'sqlite':
        run('./configure', dest, '--disable-static', '--enable-fts5', '--enable-rtree')
        run('make', parallel, 'libsqlite3.so', 'LDFLAGS.libsqlite3.soname=-Wl,-soname,libsqlite3.so.0')
        run('make', 'install-dll', 'install-headers', 'install-pc')
    elif system == 'openssl':
        run('./Configure', 'linux-x86_64', dest, '--openssldir=/etc/ssl', *options)
        run('make', parallel, 'build_libs')
        run('make', 'install_sw')
    else:
        raise ValueError(f'Unknown build system for {name}: {system}')


def ensure_prefix(cache, host_env, jobs):
    pins = {pkg[0]: pkg for pkg in deps.manifest.APPIMAGE}
    if RECIPES.keys() != pins.keys():
        raise ValueError(f'AppImage recipe mismatch: {RECIPES.keys() ^ pins.keys()}')
    work = cache / cache_key()
    prefix = work / 'prefix'
    sdk, env = toolchain(cache, prefix, host_env)

    def build(name, source, log):
        build_package(name, source, prefix, sdk, env, jobs, log)

    deps.build_all(work, [pins[name] for name in RECIPES], build,
                   requires=deps.graph.LINUX, prepare=lambda p: prepare_prefix(p, host_env))
    return work, env
