# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build an isolated macOS arm64 dependency prefix from pinned source archives."""

import concurrent.futures
import hashlib
import os
import shutil
import subprocess
import tarfile
import time
from pathlib import Path

ARCH = "arm64"
DEFAULT_DEPLOYMENT_TARGET = "13.0"

PACKAGES = [
    (
        "gettext",
        "1.0",
        "https://ftpmirror.gnu.org/gnu/gettext/gettext-1.0.tar.gz",
        "85d99b79c981a404874c02e0342176cf75c7698e2b51fe41031cf6526d974f1a",
    ),
    (
        "pcre2",
        "10.49",
        "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.49/pcre2-10.49.tar.bz2",
        "53c156e1ba416a20da8e65395daa132da0d80e76910424caca3fcdae7831d384",
    ),
    (
        "glib",
        "2.90.2",
        "https://download.gnome.org/sources/glib/2.90/glib-2.90.2.tar.xz",
        "edf473b4f5ee70a31d2410622ee605dc4a2c8c46dbc0ec53c9abbaf3960232fd",
    ),
    (
        "pixman",
        "0.46.4",
        "https://cairographics.org/releases/pixman-0.46.4.tar.gz",
        "d09c44ebc3bd5bee7021c79f922fe8fb2fb57f7320f55e97ff9914d2346a591c",
    ),
    (
        "libpng",
        "1.6.59",
        "https://downloads.sourceforge.net/project/libpng/libpng16/1.6.59/libpng-1.6.59.tar.xz",
        "d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389",
    ),
    (
        "cairo",
        "1.18.6",
        "https://cairographics.org/releases/cairo-1.18.6.tar.xz",
        "1c767308174337a74694da0f3ec069c271452163a1ef4540964c50c301f157d4",
    ),
    (
        "fribidi",
        "1.0.18",
        "https://github.com/fribidi/fribidi/releases/download/v1.0.18/fribidi-1.0.18.tar.xz",
        "1de5e8073d035388b71d0b2d452b1da1f8caeea8a7702997b401fe1b6250727f",
    ),
    (
        "harfbuzz",
        "15.2.0",
        "https://github.com/harfbuzz/harfbuzz/releases/download/15.2.0/harfbuzz-15.2.0.tar.xz",
        "e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb",
    ),
    (
        "pango",
        "1.58.3",
        "https://download.gnome.org/sources/pango/1.58/pango-1.58.3.tar.xz",
        "bab2411e28bfa926997be9846761ca67f6eb333f57d3bd6ef27fc576f9a38aac",
    ),
    (
        "jpeg-turbo",
        "3.2.1",
        "https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.1/libjpeg-turbo-3.2.1.tar.gz",
        "c27ad72a68da151177929aa969ae773a2da5ac2af9ce946079314fdac8cece7f",
    ),
    (
        "libtiff",
        "4.7.2",
        "https://download.osgeo.org/libtiff/tiff-4.7.2.tar.gz",
        "672bd7d10aee4606171afb864f3570b83340f6a33e2c186dc0512f7145ffdf6a",
    ),
    (
        "gdk-pixbuf",
        "2.44.8",
        "https://download.gnome.org/sources/gdk-pixbuf/2.44/gdk-pixbuf-2.44.8.tar.xz",
        "919f529512961a12e81cd4b4b466a48c3933469e7f9a310c6513cd4fb252ba3c",
    ),
    (
        "graphene",
        "1.10.8",
        "https://github.com/ebassi/graphene/archive/refs/tags/1.10.8.tar.gz",
        "922dc109d2dc5dc56617a29bd716c79dd84db31721a8493a13a5f79109a4a4ed",
    ),
    (
        "libepoxy",
        "1.5.10",
        "https://download.gnome.org/sources/libepoxy/1.5/libepoxy-1.5.10.tar.xz",
        "072cda4b59dd098bba8c2363a6247299db1fa89411dc221c8b81b8ee8192e623",
    ),
    (
        "gtk4",
        "4.24.2",
        "https://download.gnome.org/sources/gtk/4.24/gtk-4.24.2.tar.xz",
        "05561abc25d1b1400136bf79ab68830cb4b053d1922ae97e551b3f19755bf3cb",
    ),
    (
        "libadwaita",
        "1.10.0",
        "https://download.gnome.org/sources/libadwaita/1.10/libadwaita-1.10.0.tar.xz",
        "b1bf56239269d101a6391ad4553c910eff9cc6170b803916405477ef60a66c84",
    ),
    (
        "gtksourceview5",
        "5.22.0",
        "https://download.gnome.org/sources/gtksourceview/5.22/gtksourceview-5.22.0.tar.xz",
        "3ebce33c781e65590a450ecd3ffade480d8e3135b52ee996f1620d6c7dffbbff",
    ),
    (
        "json-glib",
        "1.10.8",
        "https://download.gnome.org/sources/json-glib/1.10/json-glib-1.10.8.tar.xz",
        "55c5c141a564245b8f8fbe7698663c87a45a7333c2a2c56f06f811ab73b212dd",
    ),
    (
        "md4c",
        "0.6.0",
        "https://github.com/mity/md4c/archive/refs/tags/v0.6.0.tar.gz",
        "4d151298125a81da3b2efa2e0eed8bdb7a9318569804e4fa4d7a2375ab83ef70",
    ),
    (
        "libnghttp2",
        "1.71.0",
        "https://github.com/nghttp2/nghttp2/releases/download/v1.71.0/nghttp2-1.71.0.tar.gz",
        "0cdd35ecec77919b4b7b245f87fe8d2216e3d62da854eb0838c594ff058042fc",
    ),
    (
        "libpsl",
        "0.23.3",
        "https://github.com/rockdaboot/libpsl/releases/download/0.23.3/libpsl-0.23.3.tar.gz",
        "93941f85a1e7bd593fa94f299233cb5dfc91cd144fd9a78a6ceb75001c5b03be",
    ),
    (
        "libsoup",
        "3.8.1",
        "https://download.gnome.org/sources/libsoup/3.8/libsoup-3.8.1.tar.xz",
        "5013dcef9136f6f861e6529fca578af50c1f52a39219027fb5aff652d1371a04",
    ),
    (
        "openssl",
        "3.5.10",
        "https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz",
        "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03",
    ),
    (
        "glib-networking",
        "2.90.1",
        "https://download.gnome.org/sources/glib-networking/2.90/glib-networking-2.90.1.tar.xz",
        "ea95636590098355a05e3027579dba1a9a950b05e456b2488ea03d82e4b6c18a",
    ),
    (
        "adwaita-icon-theme",
        "51.0",
        "https://download.gnome.org/sources/adwaita-icon-theme/51/adwaita-icon-theme-51.0.tar.xz",
        "ba561cf3c96305a47179fa5605856ad695c9238ea07f7093aebd9ba80c4e323b",
    ),
    (
        "hicolor-icon-theme",
        "0.18",
        "https://icon-theme.freedesktop.org/releases/hicolor-icon-theme-0.18.tar.xz",
        "db0e50a80aa3bf64bb45cbca5cf9f75efd9348cf2ac690b907435238c3cf81d7",
    ),
]

CACERT = (
    "ca-certificates",
    "2026-12-03",
    "https://curl.se/ca/cacert-2026-12-03.pem",
    "e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12",
)

REQUIRED_TOOLS = (
    "blueprint-compiler",
    "clang",
    "cmake",
    "curl",
    "iconutil",
    "make",
    "meson",
    "msgfmt",
    "ninja",
    "perl",
    "pkg-config",
    "xcrun",
)


def read(*args):
    return subprocess.check_output(args, text=True).strip()


def sdk_path():
    return read("xcrun", "--show-sdk-path")


def check_tools(env):
    missing = [tool for tool in REQUIRED_TOOLS
               if shutil.which(tool, path=env["PATH"]) is None]
    if missing:
        raise ValueError(
            "Missing build tools: " + ", ".join(missing) + ". "
            "Install them with Xcode Command Line Tools and: "
            "brew install meson ninja cmake pkgconf blueprint-compiler "
            "gettext"
        )


def build_env(prefix, deployment_target):
    sdk = sdk_path()
    env = os.environ.copy()
    path_parts = [str(prefix / "bin")]
    for entry in env.get("PATH", "").split(os.pathsep):
        if entry and entry not in path_parts:
            path_parts.append(entry)
    for fallback in ("/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin"):
        if fallback not in path_parts:
            path_parts.append(fallback)
    env["PATH"] = os.pathsep.join(path_parts)
    env["MACOSX_DEPLOYMENT_TARGET"] = deployment_target
    env["SDKROOT"] = sdk
    env["PKG_CONFIG_LIBDIR"] = f"{prefix}/lib/pkgconfig:{prefix}/share/pkgconfig"
    env.pop("PKG_CONFIG_PATH", None)
    env["CC"] = "clang"
    env["CXX"] = "clang++"
    env["OBJC"] = "clang"
    common = f"-arch {ARCH} -mmacosx-version-min={deployment_target} -isysroot {sdk} -O2"
    env["CFLAGS"] = f"{common} -I{prefix}/include"
    env["CXXFLAGS"] = f"{common} -I{prefix}/include"
    env["OBJCFLAGS"] = f"{common} -I{prefix}/include"
    env["CPPFLAGS"] = f"-I{prefix}/include"
    env["LDFLAGS"] = (
        f"-arch {ARCH} -mmacosx-version-min={deployment_target} "
        f"-isysroot {sdk} -L{prefix}/lib -Wl,-rpath,{prefix}/lib"
    )
    env["CMAKE_PREFIX_PATH"] = str(prefix)
    env["CMAKE_IGNORE_PREFIX_PATH"] = "/opt/homebrew;/usr/local"
    env["ACLOCAL_PATH"] = f"{prefix}/share/aclocal"
    return env


# The macOS SDK ships these libraries without .pc files; synthesize them so
# Meson and CMake resolve the system libraries inside the isolated prefix.
def write_system_pcs(prefix):
    sdk = sdk_path()
    pcdir = prefix / "lib/pkgconfig"
    pcdir.mkdir(parents=True, exist_ok=True)
    pcs = {
        "zlib.pc": (
            "Name: zlib\n"
            "Description: zlib compression library (macOS SDK)\n"
            "Version: 1.2.12\n"
            "Libs: -lz\n"
            f"Cflags: -I{sdk}/usr/include\n"
        ),
        "libffi.pc": (
            "Name: libffi\n"
            "Description: Foreign Function Interface (macOS SDK)\n"
            "Version: 3.4.2\n"
            "Libs: -lffi\n"
            f"Cflags: -I{sdk}/usr/include/ffi\n"
        ),
        "sqlite3.pc": (
            "Name: SQLite\n"
            "Description: SQL database engine (macOS SDK)\n"
            "Version: 3.39.5\n"
            "Libs: -lsqlite3\n"
            f"Cflags: -I{sdk}/usr/include\n"
        ),
        "libxml-2.0.pc": (
            "Name: libXML\n"
            "Description: libXML library (macOS SDK)\n"
            "Version: 2.9.13\n"
            "Libs: -lxml2\n"
            f"Cflags: -I{sdk}/usr/include/libxml2\n"
        ),
    }
    for name, body in pcs.items():
        (pcdir / name).write_text(body, encoding="utf-8")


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


def fetch_verified(url, expected_sha256, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists() and dest.stat().st_size > 0:
        if sha256_file(dest) == expected_sha256:
            return dest
        dest.unlink()
    tmp = dest.with_suffix(dest.suffix + ".part")
    subprocess.run(
        ["curl", "-fsSL", "--retry", "3", "-o", str(tmp), url],
        check=True,
    )
    verify_sha256(tmp, expected_sha256)
    tmp.replace(dest)
    return dest


def prefetch_all(downloads_dir, pending_packages):
    items = [(url, sha, downloads_dir / Path(url).name)
             for _, _, url, sha in pending_packages]
    items.append((CACERT[2], CACERT[3], downloads_dir / Path(CACERT[2]).name))
    missing = [item for item in items if not item[2].exists()]
    if not missing:
        return
    print(f"Downloading {len(missing)} source archive(s)...", flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
        futures = {
            pool.submit(fetch_verified, url, sha, dest): dest.name
            for url, sha, dest in missing
        }
        for future in concurrent.futures.as_completed(futures):
            name = futures[future]
            path = future.result()
            size_mb = path.stat().st_size / 1024 / 1024
            print(f"  [fetch] {name} ({size_mb:.1f} MiB)", flush=True)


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


def run_logged(cmd, cwd, env, logf):
    logf.write(f"\n>>> CMD: {' '.join(map(str, cmd))}\n>>> CWD: {cwd}\n")
    logf.flush()
    res = subprocess.run(cmd, cwd=cwd, env=env, stdout=logf,
                         stderr=subprocess.STDOUT)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(map(str, cmd))}"
        )


def meson_build(src_dir, bld_dir, prefix, extra_args, env, ncpu, logf):
    if bld_dir.exists():
        shutil.rmtree(bld_dir)
    run_logged(
        [
            "meson", "setup", str(bld_dir), str(src_dir),
            f"--prefix={prefix}",
            "--libdir=lib",
            "--buildtype=release",
            "--default-library=shared",
            *extra_args,
        ],
        cwd=src_dir, env=env, logf=logf,
    )
    run_logged(["meson", "compile", "-C", str(bld_dir), "-j", ncpu],
               cwd=src_dir, env=env, logf=logf)
    run_logged(["meson", "install", "-C", str(bld_dir)],
               cwd=src_dir, env=env, logf=logf)


def cmake_build(src_dir, bld_dir, prefix, target, extra_args, env, ncpu, logf):
    if bld_dir.exists():
        shutil.rmtree(bld_dir)
    run_logged(
        [
            "cmake", "-S", str(src_dir), "-B", str(bld_dir), "-G", "Ninja",
            f"-DCMAKE_INSTALL_PREFIX={prefix}",
            "-DCMAKE_INSTALL_LIBDIR=lib",
            "-DCMAKE_BUILD_TYPE=Release",
            f"-DCMAKE_OSX_ARCHITECTURES={ARCH}",
            f"-DCMAKE_OSX_DEPLOYMENT_TARGET={target}",
            f"-DCMAKE_OSX_SYSROOT={env['SDKROOT']}",
            f"-DCMAKE_PREFIX_PATH={prefix}",
            "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local",
            f"-DCMAKE_INSTALL_RPATH={prefix}/lib",
            f"-DCMAKE_INSTALL_NAME_DIR={prefix}/lib",
            *extra_args,
        ],
        cwd=src_dir, env=env, logf=logf,
    )
    run_logged(["cmake", "--build", str(bld_dir), "-j", ncpu],
               cwd=src_dir, env=env, logf=logf)
    run_logged(["cmake", "--install", str(bld_dir)],
               cwd=src_dir, env=env, logf=logf)


def build_package(name, version, url, sha256, layout, target, env, ncpu):
    stamp = layout["stamps"] / f"{name}-{version}.done"
    if stamp.exists():
        return

    t0 = time.time()
    print(f"  [build] {name} {version} ...", flush=True)
    tarball = fetch_verified(url, sha256, layout["downloads"] / Path(url).name)
    src_dir = extract(tarball, layout["src"] / f"{name}-{version}")
    bld_dir = layout["build"] / f"{name}-{version}"
    prefix = layout["prefix"]
    log_path = layout["logs"] / f"{name}.log"
    layout["logs"].mkdir(parents=True, exist_ok=True)

    try:
        with log_path.open("w", encoding="utf-8") as logf:
            if name == "gettext":
                rt = src_dir / "gettext-runtime"
                run_logged(
                    [
                        "./configure", f"--prefix={prefix}",
                        "--disable-static", "--enable-shared",
                        "--disable-java", "--disable-csharp", "--disable-c++",
                        "--disable-libasprintf", "--without-emacs",
                        "--with-included-gettext",
                    ],
                    cwd=rt, env=env, logf=logf,
                )
                run_logged(["make", f"-j{ncpu}"], cwd=rt, env=env, logf=logf)
                run_logged(["make", "install"], cwd=rt, env=env, logf=logf)

            elif name == "pcre2":
                cmake_build(src_dir, bld_dir, prefix, target, [
                    "-DBUILD_SHARED_LIBS=ON",
                    "-DBUILD_STATIC_LIBS=OFF",
                    "-DPCRE2_BUILD_PCRE2GREP=OFF",
                    "-DPCRE2_BUILD_TESTS=OFF",
                    "-DPCRE2_SUPPORT_JIT=ON",
                    "-DPCRE2_SUPPORT_UNICODE=ON",
                ], env, ncpu, logf)

            elif name == "glib":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dbsymbolic_functions=false",
                    "-Ddtrace=disabled",
                    "-Dtests=false",
                    "-Dintrospection=disabled",
                    "-Ddocumentation=false",
                    "-Dman-pages=disabled",
                    "-Dlibmount=disabled",
                    "-Dselinux=disabled",
                    "-Dsysprof=disabled",
                ], env, ncpu, logf)
                # GLib's generated pkg-config file omits the prefix libdir
                # before -lintl, breaking downstream link checks.
                pc = prefix / "lib/pkgconfig/glib-2.0.pc"
                txt = pc.read_text(encoding="utf-8")
                if f"-L{prefix}/lib" not in txt and "-lintl" in txt:
                    pc.write_text(
                        txt.replace("-lintl", f"-L{prefix}/lib -lintl"),
                        encoding="utf-8",
                    )

            elif name == "pixman":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dtests=disabled",
                    "-Ddemos=disabled",
                    "-Dgtk=disabled",
                    "-Dlibpng=disabled",
                ], env, ncpu, logf)

            elif name == "libpng":
                cmake_build(src_dir, bld_dir, prefix, target, [
                    "-DPNG_SHARED=ON",
                    "-DPNG_STATIC=OFF",
                    "-DPNG_TESTS=OFF",
                    "-DPNG_TOOLS=OFF",
                ], env, ncpu, logf)

            elif name == "cairo":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dquartz=enabled",
                    "-Dpng=enabled",
                    "-Dglib=enabled",
                    "-Dzlib=enabled",
                    "-Dfontconfig=disabled",
                    "-Dfreetype=disabled",
                    "-Dxcb=disabled",
                    "-Dxlib=disabled",
                    "-Dxlib-xcb=disabled",
                    "-Dtests=disabled",
                    "-Dspectre=disabled",
                    "-Dsymbol-lookup=disabled",
                    "-Dtee=disabled",
                ], env, ncpu, logf)

            elif name == "fribidi":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Ddocs=false",
                    "-Dtests=false",
                    "-Dbin=false",
                ], env, ncpu, logf)

            elif name == "harfbuzz":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dcoretext=enabled",
                    "-Dglib=enabled",
                    "-Dgobject=enabled",
                    "-Dcairo=disabled",
                    "-Dfreetype=disabled",
                    "-Dgraphite=disabled",
                    "-Dgraphite2=disabled",
                    "-Dicu=disabled",
                    "-Dintrospection=disabled",
                    "-Dtests=disabled",
                    "-Ddocs=disabled",
                    "-Dutilities=disabled",
                ], env, ncpu, logf)

            elif name == "pango":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dcairo=enabled",
                    "-Dfontconfig=disabled",
                    "-Dfreetype=disabled",
                    "-Dlibthai=disabled",
                    "-Dintrospection=disabled",
                    "-Ddocumentation=false",
                    "-Dbuild-testsuite=false",
                    "-Dbuild-examples=false",
                    "-Dsysprof=disabled",
                ], env, ncpu, logf)

            elif name == "jpeg-turbo":
                cmake_build(src_dir, bld_dir, prefix, target, [
                    "-DENABLE_SHARED=ON",
                    "-DENABLE_STATIC=OFF",
                    "-DWITH_JPEG8=ON",
                    "-DWITH_TURBOJPEG=OFF",
                ], env, ncpu, logf)

            elif name == "libtiff":
                cmake_build(src_dir, bld_dir, prefix, target, [
                    "-DBUILD_SHARED_LIBS=ON",
                    "-Dtiff-tools=OFF",
                    "-Dtiff-tests=OFF",
                    "-Dtiff-contrib=OFF",
                    "-Dtiff-docs=OFF",
                    "-Dzstd=OFF",
                    "-Dlzma=OFF",
                    "-Dwebp=OFF",
                    "-Dlibdeflate=OFF",
                    "-Dlerc=OFF",
                    "-Djbig=OFF",
                    "-Dcxx=OFF",
                ], env, ncpu, logf)

            elif name == "gdk-pixbuf":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dpng=enabled",
                    "-Djpeg=enabled",
                    "-Dgif=enabled",
                    "-Dtiff=disabled",
                    "-Dothers=disabled",
                    "-Dbuiltin_loaders=all",
                    "-Dglycin=disabled",
                    "-Dintrospection=disabled",
                    "-Dtests=false",
                    "-Dinstalled_tests=false",
                    "-Dman=false",
                    "-Ddocumentation=false",
                    "-Drelocatable=false",
                    "-Dnative_windows_loaders=false",
                ], env, ncpu, logf)

            elif name == "graphene":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dtests=false",
                    "-Dinstalled_tests=false",
                    "-Dgobject_types=true",
                    "-Dintrospection=disabled",
                    "-Dgtk_doc=false",
                ], env, ncpu, logf)

            elif name == "libepoxy":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dtests=false",
                    "-Ddocs=false",
                    "-Dglx=no",
                    "-Degl=no",
                    "-Dx11=false",
                ], env, ncpu, logf)

            elif name == "gtk4":
                gtk_env = env.copy()
                gtk_env["CPPFLAGS"] = (
                    env["CPPFLAGS"]
                    + " -DG_DISABLE_ASSERT -DG_DISABLE_CAST_CHECKS"
                )
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dmacos-backend=true",
                    "-Dx11-backend=false",
                    "-Dwayland-backend=false",
                    "-Dbroadway-backend=false",
                    "-Dmedia-gstreamer=disabled",
                    "-Dprint-cups=disabled",
                    "-Dvulkan=disabled",
                    "-Dintrospection=disabled",
                    "-Ddocumentation=false",
                    "-Dman-pages=false",
                    "-Dbuild-examples=false",
                    "-Dbuild-demos=false",
                    "-Dbuild-tests=false",
                    "-Dbuild-testsuite=false",
                    "-Dtracker=disabled",
                    "-Dcolord=disabled",
                    "-Dcloudproviders=disabled",
                    "-Dsysprof=disabled",
                ], gtk_env, ncpu, logf)

            elif name == "libadwaita":
                meson_build(src_dir, bld_dir, prefix, [
                    "--force-fallback-for=ministream",
                    "-Dintrospection=disabled",
                    "-Dvapi=false",
                    "-Ddocumentation=false",
                    "-Dtests=false",
                    "-Dexamples=false",
                ], env, ncpu, logf)

            elif name == "gtksourceview5":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dintrospection=disabled",
                    "-Dvapi=false",
                    "-Ddocumentation=false",
                    "-Dbuild-testsuite=false",
                    "-Dsysprof=false",
                ], env, ncpu, logf)

            elif name == "json-glib":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dintrospection=disabled",
                    "-Ddocumentation=disabled",
                    "-Dman=false",
                    "-Dtests=false",
                    "-Dinstalled_tests=false",
                ], env, ncpu, logf)

            elif name == "md4c":
                cmake_build(src_dir, bld_dir, prefix, target, [
                    "-DBUILD_SHARED_LIBS=ON",
                    "-DBUILD_MD2HTML_EXECUTABLE=OFF",
                ], env, ncpu, logf)

            elif name == "libnghttp2":
                cmake_build(src_dir, bld_dir, prefix, target, [
                    "-DENABLE_LIB_ONLY=ON",
                    "-DBUILD_SHARED_LIBS=ON",
                    "-DBUILD_STATIC_LIBS=OFF",
                    "-DBUILD_TESTING=OFF",
                ], env, ncpu, logf)

            elif name == "libpsl":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Druntime=libicucore",
                    "-Dbuiltin=true",
                    "-Ddocs=false",
                    "-Dtests=false",
                ], env, ncpu, logf)

            elif name == "libsoup":
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dvapi=disabled",
                    "-Dintrospection=disabled",
                    "-Ddocs=disabled",
                    "-Dtests=false",
                    "-Dinstalled_tests=false",
                    "-Dbrotli=disabled",
                    "-Dzstd=disabled",
                    "-Dgssapi=disabled",
                    "-Dntlm=disabled",
                    "-Dsysprof=disabled",
                    "-Dtls_check=false",
                    "-Dpkcs11_tests=disabled",
                ], env, ncpu, logf)

            elif name == "openssl":
                run_logged(
                    [
                        "./Configure", "darwin64-arm64-cc",
                        f"--prefix={prefix}",
                        f"--openssldir={prefix}/etc/ssl",
                        "shared", "no-apps", "no-tests", "no-docs", "no-legacy",
                        f"-mmacosx-version-min={target}",
                        "-isysroot", env["SDKROOT"],
                    ],
                    cwd=src_dir, env=env, logf=logf,
                )
                run_logged(["make", f"-j{ncpu}", "build_libs"],
                           cwd=src_dir, env=env, logf=logf)
                run_logged(["make", "install_sw"],
                           cwd=src_dir, env=env, logf=logf)

            elif name == "glib-networking":
                # Avoid failing on -Werror=declaration-after-statement with
                # Clang and macOS SDK headers in glib-networking.
                gn_env = env.copy()
                gn_env["CFLAGS"] = (
                    env["CFLAGS"] + " -Wno-error=declaration-after-statement"
                )
                meson_build(src_dir, bld_dir, prefix, [
                    "-Dgnutls=disabled",
                    "-Dopenssl=enabled",
                    "-Dlibproxy=disabled",
                    "-Dgnome_proxy=disabled",
                    "-Dinstalled_tests=false",
                ], gn_env, ncpu, logf)

            elif name in {"adwaita-icon-theme", "hicolor-icon-theme"}:
                meson_build(src_dir, bld_dir, prefix, [], env, ncpu, logf)

            else:
                raise ValueError(f"Unknown package: {name}")
    except Exception:
        tail = log_path.read_text(errors="replace").splitlines()[-30:]
        raise RuntimeError(
            f"Failed building {name} {version} (see {log_path}):\n"
            + "\n".join(tail)
        )

    copy_licenses(src_dir, prefix, name, version)
    layout["stamps"].mkdir(parents=True, exist_ok=True)
    stamp.write_text(f"{time.time() - t0:.1f}s\n", encoding="utf-8")
    print(f"  [done]  {name} {version} ({time.time() - t0:.1f}s)", flush=True)


def ensure_prefix(cache_root, deployment_target=DEFAULT_DEPLOYMENT_TARGET):
    cache_root = Path(cache_root).resolve()
    target_root = cache_root / f"macos-{deployment_target}-{ARCH}"
    layout = {
        "downloads": cache_root / "downloads",
        "root": target_root,
        "src": target_root / "src",
        "build": target_root / "build",
        "prefix": target_root / "prefix",
        "stamps": target_root / "stamps",
        "logs": target_root / "logs",
    }
    for directory in layout.values():
        directory.mkdir(parents=True, exist_ok=True)

    env = build_env(layout["prefix"], deployment_target)
    check_tools(env)
    write_system_pcs(layout["prefix"])

    pending = [
        pkg for pkg in PACKAGES
        if not (layout["stamps"] / f"{pkg[0]}-{pkg[1]}.done").exists()
    ]
    if pending or not (layout["prefix"] / "share/ca-certificates/cacert.pem").exists():
        prefetch_all(layout["downloads"], pending)

    ncpu = str(os.cpu_count() or 8)
    for name, version, url, sha256 in PACKAGES:
        build_package(name, version, url, sha256, layout, deployment_target,
                      env, ncpu)

    cacert_dl = fetch_verified(
        CACERT[2], CACERT[3], layout["downloads"] / Path(CACERT[2]).name
    )
    cacert_dst = layout["prefix"] / "share/ca-certificates/cacert.pem"
    cacert_dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(cacert_dl, cacert_dst)

    return layout["prefix"], target_root, env
