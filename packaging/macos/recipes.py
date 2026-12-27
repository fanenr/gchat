# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build an isolated macOS arm64 dependency prefix from pinned source archives."""

import os
import shutil
import subprocess
from pathlib import Path

import deps
from deps.manifest import CACERT, MACOS_PACKAGES
from deps.options import SHARED


ARCH = "arm64"
DEFAULT_DEPLOYMENT_TARGET = "13.0"

PLATFORM_OPTIONS = {
    "cairo": ("-Dquartz=enabled", "-Dfontconfig=disabled", "-Dfreetype=disabled", "-Dxlib=disabled"),
    "harfbuzz": ("-Dcoretext=enabled", "-Dfreetype=disabled"),
    "pango": ("-Dfontconfig=disabled", "-Dfreetype=disabled"),
    "libepoxy": ("-Dglx=no", "-Degl=no", "-Dx11=false"),
    "gtk4": ("-Dmacos-backend=true", "-Dx11-backend=false", "-Dwayland-backend=false"),
    "libpsl": ("-Druntime=libicucore",),
}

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
    "patch",
    "strip",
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
    common = f"-arch {ARCH} -mmacosx-version-min={deployment_target} -isysroot {sdk} -Oz"
    env["CFLAGS"] = f"{common} -I{prefix}/include"
    env["CXXFLAGS"] = f"{common} -I{prefix}/include"
    env["OBJCFLAGS"] = f"{common} -I{prefix}/include"
    env["CPPFLAGS"] = f"-I{prefix}/include"
    env["LDFLAGS"] = (
        f"-arch {ARCH} -mmacosx-version-min={deployment_target} "
        f"-isysroot {sdk} -L{prefix}/lib -Wl,-rpath,{prefix}/lib -Wl,-dead_strip"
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


def build_package(name, src, prefix, target, env, jobs, log):
    def run(*command, cwd=src):
        print(">>>", *command, file=log, flush=True)
        subprocess.run(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

    dest = f"--prefix={prefix}"
    parallel = f"-j{jobs}"
    if name == "gettext":
        runtime = src / "gettext-runtime"
        run("./configure", dest, "--disable-static", "--enable-shared", "--disable-java",
            "--disable-csharp", "--disable-c++", "--disable-libasprintf", "--without-emacs",
            "--with-included-gettext", cwd=runtime)
        run("make", parallel, cwd=runtime)
        run("make", "install", cwd=runtime)
        return

    system, *options = SHARED[name]
    options.extend(PLATFORM_OPTIONS.get(name, ()))
    if name == "gtk4":
        env = dict(env, CPPFLAGS=env["CPPFLAGS"] + " -DG_DISABLE_ASSERT -DG_DISABLE_CAST_CHECKS")
    elif name == "glib-networking":
        # Clang reports declarations in SDK headers under -Werror=declaration-after-statement.
        env = dict(env, CFLAGS=env["CFLAGS"] + " -Wno-error=declaration-after-statement")

    if system == "sass":
        deps.build_sass_tool(name, prefix, env, jobs, run)
    elif system == "meson":
        run("meson", "setup", "b", dest, "--libdir=lib", "--buildtype=release",
            "--default-library=shared", "--wrap-mode=nodownload", *options)
        run("meson", "compile", "-C", "b", "-j", str(jobs))
        run("meson", "install", "-C", "b", "--no-rebuild")
    elif system == "cmake":
        run("cmake", "-S", ".", "-B", "b", "-G", "Ninja", f"-DCMAKE_INSTALL_PREFIX={prefix}",
            "-DCMAKE_INSTALL_LIBDIR=lib", "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=ON",
            "-DCMAKE_C_FLAGS_RELEASE=-Oz -DNDEBUG", "-DCMAKE_CXX_FLAGS_RELEASE=-Oz -DNDEBUG",
            f"-DCMAKE_OSX_ARCHITECTURES={ARCH}", f"-DCMAKE_OSX_DEPLOYMENT_TARGET={target}",
            f"-DCMAKE_OSX_SYSROOT={env['SDKROOT']}", f"-DCMAKE_PREFIX_PATH={prefix}",
            "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local",
            f"-DCMAKE_INSTALL_RPATH={prefix}/lib", f"-DCMAKE_INSTALL_NAME_DIR={prefix}/lib",
            *options)
        run("cmake", "--build", "b", parallel)
        run("cmake", "--install", "b")
    elif system == "openssl":
        run("./Configure", "darwin64-arm64-cc", dest, f"--openssldir={prefix}/etc/ssl",
            *options, f"-mmacosx-version-min={target}", "-isysroot", env["SDKROOT"])
        run("make", parallel, "build_libs")
        run("make", "install_sw")
    else:
        raise ValueError(f"Unknown build system for {name}: {system}")

    if name == "glib":
        # GLib's generated pkg-config file omits the prefix libdir before -lintl.
        pc = prefix / "lib/pkgconfig/glib-2.0.pc"
        text = pc.read_text(encoding="utf-8")
        if f"-L{prefix}/lib" not in text and "-lintl" in text:
            pc.write_text(text.replace("-lintl", f"-L{prefix}/lib -lintl"), encoding="utf-8")


def ensure_prefix(cache_root, deployment_target=DEFAULT_DEPLOYMENT_TARGET):
    cache_root = Path(cache_root).resolve()
    key = deps.runtime_key(MACOS_PACKAGES, Path(__file__))
    work = cache_root / f"macos-{deployment_target}-{ARCH}-{key}"
    prefix = work / "prefix"
    env = build_env(prefix, deployment_target)
    check_tools(env)
    jobs = os.cpu_count() or 8

    def build(name, source, log):
        build_package(name, source, prefix, deployment_target, env, jobs, log)

    # A custom DMG cache is self-contained, including its source archives.
    downloads = (deps.DOWNLOADS if cache_root == deps.CACHE / "macos"
                 else cache_root / "downloads")
    deps.build_all(work, MACOS_PACKAGES, build, requires=deps.graph.MACOS,
                   downloads=downloads, prepare=write_system_pcs)
    certs = prefix / "share/ca-certificates/cacert.pem"
    certs.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(deps.fetch_verified(CACERT, downloads), certs)
    return prefix, work, env
