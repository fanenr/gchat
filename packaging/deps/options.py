# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build system and common flags for the sources shared by DMG and AppImage."""

# Platform recipes supply their own backends, SDK flags and build order.
SHARED = {
    "pcre2": (
        "cmake", "-DBUILD_STATIC_LIBS=OFF", "-DPCRE2_BUILD_PCRE2GREP=OFF",
        "-DPCRE2_BUILD_TESTS=OFF", "-DPCRE2_SUPPORT_JIT=ON", "-DPCRE2_SUPPORT_UNICODE=ON",
    ),
    "glib": (
        "meson", "-Db_lto=true", "-Dbsymbolic_functions=false", "-Ddtrace=disabled",
        "-Dtests=false", "-Dintrospection=disabled", "-Ddocumentation=false",
        "-Dman-pages=disabled", "-Dlibmount=disabled", "-Dselinux=disabled",
        "-Dsysprof=disabled",
    ),
    "pixman": (
        "meson", "-Dtests=disabled", "-Ddemos=disabled", "-Dgtk=disabled", "-Dlibpng=disabled",
    ),
    "libpng": (
        "cmake", "-DPNG_SHARED=ON", "-DPNG_STATIC=OFF", "-DPNG_TESTS=OFF", "-DPNG_TOOLS=OFF",
    ),
    "cairo": (
        "meson", "-Dpng=enabled", "-Dglib=enabled", "-Dzlib=enabled", "-Dxcb=disabled",
        "-Dxlib-xcb=disabled", "-Dtests=disabled", "-Dspectre=disabled",
        "-Dsymbol-lookup=disabled", "-Dtee=disabled",
    ),
    "fribidi": ("meson", "-Ddocs=false", "-Dtests=false", "-Dbin=false"),
    "harfbuzz": (
        "meson", "-Db_lto=true", "-Dsubset=disabled", "-Dglib=enabled", "-Dgobject=enabled",
        "-Dcairo=disabled", "-Dgraphite=disabled", "-Dgraphite2=disabled", "-Dicu=disabled",
        "-Dintrospection=disabled", "-Dtests=disabled", "-Ddocs=disabled",
        "-Dutilities=disabled",
    ),
    "pango": (
        "meson", "-Dcairo=enabled", "-Dlibthai=disabled", "-Dintrospection=disabled",
        "-Ddocumentation=false", "-Dbuild-testsuite=false", "-Dbuild-examples=false",
        "-Dsysprof=disabled",
    ),
    "jpeg-turbo": (
        "cmake", "-DENABLE_SHARED=ON", "-DENABLE_STATIC=OFF", "-DWITH_JPEG8=ON",
        "-DWITH_TURBOJPEG=OFF",
    ),
    "gdk-pixbuf": (
        "meson", "-Dpng=enabled", "-Djpeg=enabled", "-Dgif=enabled", "-Dtiff=disabled",
        "-Dothers=disabled", "-Dbuiltin_loaders=all", "-Dglycin=disabled",
        "-Dintrospection=disabled", "-Dtests=false", "-Dinstalled_tests=false", "-Dman=false",
        "-Ddocumentation=false", "-Drelocatable=false", "-Dnative_windows_loaders=false",
    ),
    "graphene": (
        "meson", "-Dtests=false", "-Dinstalled_tests=false", "-Dgobject_types=true",
        "-Dintrospection=disabled", "-Dgtk_doc=false",
    ),
    "libepoxy": ("meson", "-Dtests=false", "-Ddocs=false"),
    "libsass": ("sass",),
    "sassc": ("sass",),
    "gtk4": (
        "meson", "-Db_lto=true", "-Dbroadway-backend=false", "-Dmedia-gstreamer=disabled",
        "-Dprint-cups=disabled", "-Dvulkan=disabled", "-Dintrospection=disabled",
        "-Ddocumentation=false", "-Dman-pages=false", "-Dbuild-examples=false",
        "-Dbuild-demos=false", "-Dbuild-tests=false", "-Dbuild-testsuite=false",
        "-Dtracker=disabled", "-Dcolord=disabled", "-Dcloudproviders=disabled",
        "-Dsysprof=disabled",
    ),
    "libadwaita": (
        "meson", "-Db_lto=true", "--force-fallback-for=ministream", "-Dintrospection=disabled",
        "-Dvapi=false", "-Ddocumentation=false", "-Dtests=false", "-Dexamples=false",
    ),
    "gtksourceview5": (
        "meson", "-Db_lto=true", "-Dintrospection=disabled", "-Dvapi=false",
        "-Ddocumentation=false", "-Dbuild-testsuite=false", "-Dsysprof=false",
    ),
    "json-glib": (
        "meson", "-Dintrospection=disabled", "-Ddocumentation=disabled", "-Dman=false",
        "-Dtests=false", "-Dinstalled_tests=false",
    ),
    "md4c": ("cmake", "-DBUILD_MD2HTML_EXECUTABLE=OFF"),
    "libnghttp2": (
        "cmake", "-DENABLE_LIB_ONLY=ON", "-DBUILD_STATIC_LIBS=OFF", "-DBUILD_TESTING=OFF",
    ),
    "libpsl": ("meson", "-Dtests=false", "-Dbuiltin=true", "-Ddocs=false"),
    "libsoup": (
        "meson", "-Dvapi=disabled", "-Dintrospection=disabled", "-Ddocs=disabled",
        "-Dtests=false", "-Dinstalled_tests=false", "-Dbrotli=disabled", "-Dzstd=disabled",
        "-Dgssapi=disabled", "-Dntlm=disabled", "-Dsysprof=disabled", "-Dtls_check=false",
        "-Dpkcs11_tests=disabled",
    ),
    "openssl": (
        "openssl", "shared", "no-apps", "no-docs", "no-tests", "no-legacy", "no-quic",
        "no-ssl-trace", "no-comp", "no-engine",
    ),
    "glib-networking": (
        "meson", "-Dgnutls=disabled", "-Dopenssl=enabled", "-Dlibproxy=disabled",
        "-Dgnome_proxy=disabled", "-Dinstalled_tests=false",
    ),
    "adwaita-icon-theme": ("meson",),
    "hicolor-icon-theme": ("meson",),
}
