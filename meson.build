project('otium', ['c', 'cpp'],
  version: '0.1.0',
  meson_version: '>= 1.6',
  default_options: [
    'c_std=c23',
    'cpp_std=c++20',
    'buildtype=debugoptimized',
    'warning_level=3',
    'werror=true',
  ])

cc = meson.get_compiler('c')
fs = import('fs')
source_root = meson.project_source_root()
build_root = meson.project_build_root()
extension = host_machine.system() == 'darwin' ? 'dylib' : 'so'
dl = dependency('dl', required: false)
libm = cc.find_library('m', required: false)
native_include = include_directories('native')

# Native bridges, compiled with fewer warnings than the runtime because they
# follow their libraries' conventions.
native_options = ['warning_level=2']

bestline = static_library('bestline', 'native/vendor/bestline/bestline.c',
  pic: true, override_options: ['warning_level=0', 'werror=false'])

line = both_libraries('otium-line', 'native/line/line-edit.c',
  include_directories: include_directories('native/vendor/bestline'),
  link_whole: bestline, override_options: native_options)

# Two copies of the FFI test fixture, told apart by fixture_id().
ffi_fixtures = []
foreach identity : ['17', '29']
  ffi_fixtures += shared_module('ffi-fixture-' + identity, 'tests/ffi/fixture.c',
    c_args: '-DFIXTURE_ID=' + identity, dependencies: dependency('threads'),
    name_prefix: '', name_suffix: extension,
    build_by_default: false, override_options: native_options + ['c_std=c11'])
endforeach

python = find_program('python3')
subdir('c')
# Built here so the launcher finds it in OTIUM_BUILD.
otium = executable('otium', 'c/src/main.c',
  c_args: runtime_args, include_directories: native_include, link_with: line.get_static_lib(),
  dependencies: libotium_dep, override_options: runtime_options)

# The boot file VM processes start from: the expander, core and the bytecode
# compiler, in bytecode. Nothing can compile them before they're loaded, so a
# VM started from the checked-in c/otium-vm.boot compiles them (stage 1), and
# one started from stage 1 compiles them again with today's sources. Refresh
# the seed with just vm-seed.
vm_boot_sources = files('lib/otium/expander.ot', 'lib/otium/core.ot', 'lib/otium/loop.ot',
  'c/src/primitives.ot', 'lib/otium/compiler/convert.ot', 'lib/otium/compiler/known.ot',
  'lib/otium/compiler/options.ot', 'lib/otium/compiler/bytecode.ot',
  'lib/otium/compiler/boot.ot', 'lib/otium/compiler/fasl.ot', 'lib/otium/compiler/toplevel.ot')
vm_boot_command = [otium, '--c.vm', '--no-project', '-L', source_root / 'lib', '-e',
  '(require otium.compiler.boot :as boot) (boot/build-vm "@OUTPUT@" "@0@" "@1@") (exit 0)'.format(
    source_root / 'lib', source_root / 'c/src/primitives.ot')]
vm_boot_stage1 = custom_target('otium-vm-stage1.boot', output: 'otium-vm-stage1.boot',
  depend_files: vm_boot_sources + files('c/otium-vm.boot'), command: vm_boot_command,
  env: {'OTIUM_VM_BOOT': source_root / 'c/otium-vm.boot'})
vm_boot = custom_target('otium-vm.boot', output: 'otium-vm.boot', depend_files: vm_boot_sources,
  depends: vm_boot_stage1, command: vm_boot_command,
  env: {'OTIUM_VM_BOOT': vm_boot_stage1.full_path()}, build_by_default: true)

# The boot file native processes start from: the VM compiles the expander,
# core and the native compiler to native code.
if native_enabled
  boot_sources = files('lib/otium/expander.ot', 'lib/otium/core.ot', 'lib/otium/loop.ot',
    'c/src/primitives.ot', 'lib/otium/compiler.ot', 'lib/otium/compiler/convert.ot',
    'lib/otium/compiler/lower.ot', 'lib/otium/compiler/alloc.ot', 'lib/otium/compiler/emit.ot',
    'lib/otium/compiler/fasl.ot', 'lib/otium/compiler/boot.ot', 'lib/otium/compiler/known.ot',
    'lib/otium/compiler/options.ot', 'lib/otium/compiler/rescope.ot', 'lib/otium/compiler/ir.ot',
    'lib/otium/compiler/inline.ot', 'lib/otium/compiler/types.ot',
    'lib/otium/compiler/toplevel.ot')
  boot_command = [otium, '--c.vm', '--no-project', '-L', source_root / 'lib', '-e',
    '(require otium.compiler.boot :as boot) (boot/build-standard "@OUTPUT@" "@0@" "@1@") (exit 0)'.format(
      source_root / 'lib', source_root / 'c/src/primitives.ot')]
  custom_target('otium.boot', output: 'otium.boot', depend_files: boot_sources,
    depends: vm_boot, command: boot_command, build_by_default: true)
  # The same, compiled with the optimizer switched off, for comparing
  # (benchmarks/opt-compare.py): OTIUM_BOOT picks it.
  custom_target('otium-noopt.boot', output: 'otium-noopt.boot', depend_files: boot_sources,
    depends: vm_boot, command: boot_command, env: {'OTIUM_OPT': 'none'}, build_by_default: true)
endif

# The optional UI bridge: SDL_GPU rendering (native/ui/gpu-sdl.c), text from
# HarfBuzz and FreeType, and Yoga layout.
sdl3 = dependency('sdl3', version: '>= 3.4.12', required: get_option('ui'))
harfbuzz = dependency('harfbuzz', version: '>= 4.0', required: get_option('ui'))
freetype = dependency('freetype2', required: get_option('ui'))
glslc = find_program('glslc', required: get_option('ui'))
# Yoga is always the pinned subproject, never a system copy.
yoga_project = subproject('yoga',
  required: get_option('ui').disable_auto_if(not (sdl3.found() and harfbuzz.found() and freetype.found() and glslc.found())))
ui = sdl3.found() and harfbuzz.found() and freetype.found() and glslc.found() and yoga_project.found()
if ui
  yoga = yoga_project.get_variable('yoga_dep')
  subproject('plutovg', default_options: [
    'default_library=static', 'examples=disabled', 'tests=disabled',
    'font-face-cache-load=disabled', 'warning_level=1', 'werror=false'])
  svg_project = subproject('plutosvg', default_options: [
    'default_library=static', 'freetype=disabled', 'examples=disabled',
    'tests=disabled', 'warning_level=1', 'werror=false'])
  svg = svg_project.get_variable('plutosvg_dep')
  shaders = []
  foreach stage : ['vert', 'frag']
    shaders += custom_target('rect.@0@.spv'.format(stage),
      input: 'native/ui/shaders/rect.@0@'.format(stage),
      output: 'rect.@0@.spv'.format(stage),
      command: [glslc, '@INPUT@', '-o', '@OUTPUT@'])
  endforeach
  ui_args = ['-DOTUI_FONT_DIR="@0@"'.format(source_root / 'native/ui/fonts')]
  ui_sources = ['native/ui/renderer.c', 'native/ui/gpu-sdl.c', 'native/ui/gpu-cpu.c', 'native/ui/text.c',
    'native/ui/layout.cpp']
  ui_deps = [sdl3, harfbuzz, freetype, yoga, svg, libm]
  # The WebGPU backend, picked at run time with the webgpu driver. wgpu-native
  # comes prebuilt, one wrap per platform.
  wgpu_platforms = {'linux-x86_64': host_machine.system() == 'linux' and host_machine.cpu_family() == 'x86_64',
    'macos-aarch64': host_machine.system() == 'darwin' and host_machine.cpu_family() == 'aarch64'}
  wgpu_platform = ''
  foreach name, matches : wgpu_platforms
    if matches
      wgpu_platform = name
    endif
  endforeach
  webgpu = get_option('webgpu').require(wgpu_platform != '',
    error_message: 'no prebuilt wgpu-native for this platform')
  wgpu_project = subproject('wgpu-native-' + (wgpu_platform != '' ? wgpu_platform : 'none'),
    required: webgpu)
  wgpu_library = ''
  if wgpu_project.found()
    wgpu_library = wgpu_project.get_variable('wgpu_library')
    ui_sources += 'native/ui/gpu-webgpu.c'
    ui_deps += wgpu_project.get_variable('wgpu_dep')
    ui_args += '-DOTUI_WEBGPU'
  endif
  ui_library = shared_library('otium-ui', ui_sources, shaders,
    c_args: ui_args + ['--embed-dir=' + build_root], cpp_args: ui_args,
    dependencies: ui_deps, override_options: native_options)
  ui_events = shared_library('otium-ui-test-events', 'tests/ui/events.c',
    c_args: ui_args,
    dependencies: sdl3, override_options: native_options)
  ui_text_checks = executable('otium-ui-text-checks', 'tests/ui/text-checks.c',
    c_args: ui_args,
    link_with: ui_library, dependencies: [sdl3, harfbuzz, libm], override_options: native_options)
  sdl_fixture = shared_module('sdl-fixture', 'tests/sdl/fixture.c',
    dependencies: sdl3, name_prefix: '', name_suffix: extension,
    build_by_default: false, override_options: native_options + ['c_std=c11'])

  # Native installation paths, read by Otium as data.
  sdl_library = sdl3.get_variable(pkgconfig: 'libdir') / 'libSDL3.' + extension
  configure_file(output: 'ui-config.ot', configuration: {
    'library': build_root / 'libotium-ui.' + extension, 'sdl': sdl_library,
    'webgpu': wgpu_library,
    'icons': source_root / 'native/ui/icons'},
    input: 'native/ui/ui-config.ot.in')
  configure_file(output: 'ui-test-config.ot', configuration: {
    'library': build_root / 'libotium-ui-test-events.' + extension},
    input: 'native/ui/ui-test-config.ot.in')
endif

# Connections, with TLS from an installed Mbed TLS or else the pinned subproject.
# 4.1 is a long-term release; update the pin for its security fixes.
net = get_option('net')
mbedtls = [dependency('mbedtls', version: ['>= 4.1', '< 5'], required: false),
  dependency('mbedx509', version: ['>= 4.1', '< 5'], required: false),
  dependency('mbedcrypto', required: false)]
if not (mbedtls[0].found() and mbedtls[1].found() and mbedtls[2].found())
  mbedtls_project = subproject('mbedtls', required: net,
    default_options: ['warning_level=0', 'werror=false', 'c_std=c99'])
  mbedtls = mbedtls_project.found() ? [mbedtls_project.get_variable('mbedtls_dep')] : []
endif
if net.allowed() and mbedtls.length() > 0
  net_library = shared_library('otium-net', 'native/net/net.c',
    dependencies: mbedtls + [dependency('threads')], gnu_symbol_visibility: 'hidden',
    override_options: native_options)
endif

# Running programs, for otium.command.
command_library = shared_library('otium-command', 'native/command/command.c',
  gnu_symbol_visibility: 'hidden', override_options: native_options)

# manse, the development environment built on Otium.
subdir('manse/native')

# The terminal UI library.
subdir('native/tui')

# Terminals for programs to run in.
subdir('native/terminal')

# Tests. tests/run lists the tests defined in tests.py files, and each runs as
# tests/run NAME from the source root; the launcher finds this build through
# OTIUM_BUILD.
harness = files('tests/run')
test_variables = {
  'OTIUM_BUILD': build_root,
  'PYTHONPATH': source_root / 'tools' + ':' + source_root,
}
test_env = environment(test_variables)
vm_env = environment(test_variables + {'OTIUM_VM': '1'})
add_test_setup('default', is_default: true, env: test_env,
  exclude_suites: ['native', 'gpu', 'bench'])
add_test_setup('all', env: test_env)
add_test_setup('vm', env: vm_env, exclude_suites: ['native', 'gpu', 'bench'])
test_kwargs = {'workdir': source_root, 'env': test_env}

# Compiled checks.
foreach suite : unit_suites + ['value-portable']
  test('unit ' + suite, unit_tests, args: suite.replace('-', '_') + '/', suite: 'c',
    timeout: 300, depends: ffi_fixtures + ffi_extra, kwargs: test_kwargs)
endforeach
if ui
  test('ui text', ui_text_checks, suite: 'native', kwargs: test_kwargs)
endif

features = ['ffi', 'c-host']
needed = {'': [otium, command_library], 'ffi': ffi_fixtures + [tui_native],
  'c-host': [foreign_control, ffi_extra, extension_demo, otium_amalgamation] + ffi_fixtures}
if net.allowed() and mbedtls.length() > 0
  features += 'net'
  needed += {'net': [net_library]}
endif
if ui
  # Display tests share the window server and the build's ui-test-artifacts/, so
  # they're registered as not parallel.
  features += 'ui'
  needed += {'ui': [ui_library, ui_events, sdl_fixture]}
endif
listing = run_command(python, harness, '--list', ','.join(features), check: true,
  env: test_env).stdout().strip().split('\n')
foreach line : listing
  fields = line.split('\t')
  if fields[0] == 'file'
    # Reconfigure when a definition file changes.
    fs.read(fields[1])
    continue
  endif
  depends = needed['']
  foreach need : fields[5].split(',')
    if need in needed
      depends += needed[need]
    endif
  endforeach
  test(fields[1], python, args: [harness, fields[1]], suite: fields[2],
    timeout: fields[3].to_int(), is_parallel: fields[4] == '1', depends: depends,
    kwargs: test_kwargs)
endforeach
