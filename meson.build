# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

project('gchat', 'c', version: '0.1.2',
  default_options: ['c_std=gnu11', 'warning_level=2'],
)

flatpak = get_option('flatpak')
appimage = get_option('appimage')
if flatpak and appimage
  error('Choose either the Flatpak or the AppImage install layout')
endif
linux_bundle = flatpak or appimage
app_id = 'io.github.fanenr.gchat'
locale_dir = meson.current_build_dir() / 'po'
if linux_bundle
  if host_machine.system() != 'linux'
    error('The Linux bundle install layout requires Linux')
  endif
  if flatpak
    locale_dir = get_option('prefix') / get_option('localedir')
  endif
endif

config = configuration_data()
config.set('GCHAT_APPIMAGE', appimage)
config.set_quoted('GETTEXT_PACKAGE', 'gchat')
config.set_quoted('GCHAT_APPLICATION_ID', app_id)
config.set_quoted('GCHAT_VERSION', meson.project_version())
config.set_quoted('LOCALEDIR', locale_dir)
configure_file(output: 'config.h', configuration: config)
subdir('po')

gnome = import('gnome')
blueprint = find_program('blueprint-compiler')
ui_files = []
foreach name : ['shell', 'sidebar', 'content', 'settings', 'thought']
  ui_files += custom_target(name + '-ui',
    input: 'ui' / name + '.blp',
    output: name + '.ui',
    command: [blueprint, 'compile', '--output', '@OUTPUT@', '@INPUT@'],
  )
endforeach
resources = gnome.compile_resources('gchat-resources',
  'ui/gchat.gresource.xml',
  source_dir: 'ui',
  dependencies: ui_files,
)

i18n_deps = [dependency('glib-2.0', version: '>=2.76')]
i18n_sources = files('i18n.c')
if host_machine.system() == 'darwin'
  i18n_deps += [
    dependency('appleframeworks', modules: ['CoreFoundation']),
    dependency('gio-2.0', version: '>=2.76'),
  ]
  i18n_sources += files('macos-bundle.c')
endif
i18n_dep = declare_dependency(
  sources: i18n_sources,
  dependencies: i18n_deps,
)
store_deps = [
  dependency('json-glib-1.0', version: '>=1.6'),
  dependency('sqlite3', version: '>=3.37'),
]
cc = meson.get_compiler('c')
math_dep = cc.find_library('m', required: false)
gtk_dep = dependency('gtk4', version: '>=4.14')
md_deps = [
  gtk_dep,
  dependency('libadwaita-1', version: '>=1.5'),
  dependency('md4c'),
  dependency('gtksourceview-5'),
  dependency('libsoup-3.0'),
  math_dep,
]
app_core_sources = files(
  'app.c',
  'chat-view.c',
  'image-cache.c',
  'net.c',
  'provider.c',
  'provider-settings.c',
  'proxy.c',
  'selection.c',
  'settings.c',
  'update.c',
)
md_sources = files('md-widgets.c', 'md-view.c', 'md-stream.c', 'image-decode.c')
app_deps = store_deps + md_deps
if host_machine.system() == 'darwin'
  app_deps += dependency('appleframeworks', modules: ['CFNetwork'])
endif

gchat = executable('gchat',
  ['main.c', 'store.c', resources] + app_core_sources + md_sources,
  dependencies: app_deps + [i18n_dep],
  link_depends: translations,
  install: linux_bundle,
)

if linux_bundle
  datadir = get_option('datadir')
  install_data('packaging/linux' / (app_id + '.desktop'),
    install_dir: datadir / 'applications',
  )
  install_data('packaging/linux' / (app_id + '.metainfo.xml'),
    install_dir: datadir / 'metainfo',
  )
  install_data('assets/gchat.svg', rename: app_id + '.svg',
    install_dir: datadir / 'icons/hicolor/scalable/apps',
  )
  install_data('COPYING', install_dir: datadir / 'licenses' / app_id)
endif

if (build_machine.system() == 'darwin' and host_machine.system() == 'darwin' and
    host_machine.cpu_family() == 'aarch64')
  bundle_config = configuration_data()
  bundle_config.set('APP_ID', app_id)
  bundle_config.set('VERSION', meson.project_version())
  bundle_info = configure_file(
    input: 'packaging/macos/Info.plist.in',
    output: 'gchat-Info.plist',
    configuration: bundle_config,
  )
  run_target('macos-arm64', command: [
    find_program('python3'), files('packaging/macos/dmg.py'),
    '--source', meson.project_source_root(),
    '--output', meson.current_build_dir(),
  ])
  run_target('macos-arm64-dev', command: [
    find_program('python3'), files('packaging/macos/dmg.py'), '--dev',
    '--source', meson.project_source_root(),
    '--output', meson.current_build_dir(),
  ])
  if gtk_dep.version().version_compare('>=4.22')
    icon_renderer = executable('test-render-icon',
      'packaging/macos/render-icon.c', dependencies: [gtk_dep, dependency('cairo')])
    icon_test = files('tests/test-render-icon.py')
    test('icon-render', find_program('python3'), args: [
      '-B', icon_test, icon_renderer, files('assets/gchat.svg'),
    ])
    test('icon-empty', find_program('python3'), args: [
      '-B', icon_test, icon_renderer, '--empty',
    ])
  endif
endif

if build_machine.system() == 'linux' and not meson.is_cross_build() and not linux_bundle
  if host_machine.cpu_family() == 'x86_64'
    run_target('linux-appimage', command: [
      find_program('python3'), files('packaging/linux/appimage.py'),
    ])
    run_target('linux-appimage-dev', command: [
      find_program('python3'), files('packaging/linux/appimage.py'), '--dev',
      '--output', meson.current_build_dir(),
    ])
  endif
  run_target('linux-flatpak', command: [
    find_program('sh'), files('packaging/flatpak/bundle.sh'),
    meson.project_source_root(), meson.project_version(), app_id,
  ])
endif

store_tests = executable('test-store', ['tests/test-store.c', 'store.c'],
  dependencies: store_deps + [i18n_dep],
  link_depends: translations,
  install: false,
)
app_tests = executable('test-app',
  ['tests/test-app.c', 'store.c', resources] + app_core_sources + md_sources,
  dependencies: app_deps + [i18n_dep],
  link_depends: translations,
  install: false,
)
md_tests = executable('test-md', ['tests/test-md.c'] + md_sources,
  dependencies: md_deps + [i18n_dep],
  link_depends: translations,
  install: false,
)
i18n_tests = executable('test-i18n', 'tests/test-i18n.c',
  dependencies: i18n_dep,
  link_depends: translations,
  install: false,
)
test('store', store_tests, protocol: 'tap')
test('app', app_tests, protocol: 'tap', env: [
  'LANGUAGE=en',
  'GTK_IM_MODULE=gtk-im-context-simple',
])
test('markdown', md_tests, protocol: 'tap', env: [
  'GTK_IM_MODULE=gtk-im-context-simple',
])
test('i18n', i18n_tests, protocol: 'tap')
test('translations', find_program('msgfmt'), args: [
  '--check', '--check-format', '-o', meson.current_build_dir() / 'test-zh_CN.mo',
  files('po/zh_CN.po'),
])
test('deps', find_program('python3'), args: [
  '-B', files('tests/test-deps.py'),
])
test('appimage', find_program('python3'), args: [
  '-B', files('tests/test-appimage.py'),
])
