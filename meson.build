project('fluidwall', 'c', version: '2.1.0', license: 'MIT', meson_version: '>=1.0',
        default_options: ['c_std=gnu11', 'warning_level=2', 'buildtype=release'])

prefix = get_option('prefix')
pkgdata = prefix / get_option('datadir') / 'fluidwall'
wl = import('unstable-wayland')
xdg = dependency('wayland-protocols')
protocols = [
  wl.find_protocol('xdg-shell'), wl.find_protocol('viewporter'),
  wl.find_protocol('fractional-scale', state: 'staging', version: 1),
  files('protocols/wlr-layer-shell-unstable-v1.xml'),
]
generated = []
foreach p : protocols
  generated += wl.scan_xml(p)
endforeach

pulse = dependency('libpulse-simple', required: get_option('music'))
args = ['-DDATADIR="@0@"'.format(pkgdata), '-DVERSION="@0@"'.format(meson.project_version())]
if pulse.found()
  args += '-DHAVE_PULSE'
endif
gio = [dependency('gio-2.0'), dependency('gio-unix-2.0')]
m = meson.get_compiler('c').find_library('m')

exe = executable('fluidwall',
  'src/app.c', 'src/engine.c', 'src/image.c', 'src/config.c', 'src/wallpaper.c', 'src/session.c',
  'src/music.c', 'src/x11.c', 'src/wayland.c', 'src/egl.c', 'src/selftest.c', 'src/doctor.c', generated,
  c_args: args, install: true,
  dependencies: [gio, m, pulse, dependency('epoxy'), dependency('gdk-pixbuf-2.0'), dependency('x11'),
                 dependency('xi'), dependency('xrandr'), dependency('xext'), dependency('wayland-client'),
                 dependency('wayland-egl'), dependency('wayland-cursor')])

install_data('data/default.jpg', install_dir: pkgdata)
install_data('settings/fluidwall-settings', 'settings/fluidwall-depth', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
install_data('data/io.github.ovilli.Fluidwall.desktop', install_dir: get_option('datadir') / 'applications')
install_data('data/io.github.ovilli.Fluidwall.metainfo.xml', install_dir: get_option('datadir') / 'metainfo')
install_data('data/io.github.ovilli.Fluidwall.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
# systemd looks in lib/ of the system prefixes, but in ~/.local/share of the home one
unitdir = get_option('systemduserunitdir')
if unitdir == ''
  unitdir = prefix / (prefix in ['/usr', '/usr/local'] ? 'lib' : get_option('datadir')) / 'systemd/user'
endif
configure_file(input: 'data/fluidwall.service.in', output: 'fluidwall.service',
  configuration: {'bindir': prefix / get_option('bindir')},
  install_dir: unitdir)
install_subdir('gnome-extension', install_dir: get_option('datadir') / 'gnome-shell/extensions/fluidwall@ovilli.github.io',
  strip_directory: true)

env = {'FLUIDWALL_DATA': meson.current_source_dir() / 'data'}
test('fluid', exe, args: '--test', env: env, timeout: 300)
test('config', find_program('tests/test_config.py'), args: exe, env: env)
