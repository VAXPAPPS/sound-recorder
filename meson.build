project('sound-recorder', ['cpp'],
  version: '0.1.0',
  meson_version: '>= 0.62.0',
  default_options: [
    'warning_level=2',
    'werror=false',
    'cpp_std=c++20',
  ],
)

cpp = meson.get_compiler('cpp')

enki_dep         = dependency('enki', required: true)
threads_dep      = dependency('threads', required: true)
pulse_simple_dep = dependency('libpulse-simple', required: true)
dbus_dep         = dependency('dbus-1', required: false)
m_dep            = cpp.find_library('m', required: false)

vrec_deps = [
  enki_dep,
  threads_dep,
  pulse_simple_dep,
]
vrec_args = ['-Wno-missing-field-initializers']

if dbus_dep.found()
  vrec_deps += dbus_dep
  vrec_args += ['-DVREC_HAS_DBUS=1']
endif

if m_dep.found()
  vrec_deps += m_dep
endif

vrec_src = files(
  'src/main.cpp',
  'src/core/sound_engine.cpp',
  'src/core/global_menu_exporter.cpp',
  'src/ui/recorder_app.cpp',
)

vrec_inc = [
  include_directories('src', 'src/core', 'src/ui'),
]

executable('sound-recorder',
  vrec_src,
  include_directories: vrec_inc,
  dependencies: vrec_deps,
  cpp_args: vrec_args,
  install: true,
)

install_data('sound-recorder.desktop',
  install_dir: get_option('datadir') / 'applications'
)

install_data('logo/vrecorder.svg',
  install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps',
  rename: 'sound-recorder.svg',
)

install_data('logo/vrecorder.svg',
  install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps',
  rename: 'org.vaxp.sound-recorder.svg',
)

install_data('logo/vrecorder.svg',
  install_dir: get_option('datadir') / 'pixmaps',
  rename: 'sound-recorder.svg',
)

install_subdir('locales',
  install_dir: get_option('datadir') / 'sound-recorder',
)

