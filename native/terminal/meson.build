# PTYs and libghostty-vt, for ext.pty and ext.ghostty. The reader pushes SDL
# events to wake the UI loop, so this needs SDL.
if sdl3.found()
  terminal_native = shared_library('terminal-native', 'pty.c', 'reader.c', 'cells.c',
    dependencies: [sdl3, dependency('threads'), dependency('dl')], override_options: native_options)
endif
