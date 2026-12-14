# libvterm 0.3.3 (MIT), the console's terminal emulator.
# Copied unmodified from https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz
# (sha256 09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0):
# LICENSE, include/ and src/ only; its tests, tools and Makefile are left out.
add_library(qalam_vterm STATIC
    src/encoding.c
    src/keyboard.c
    src/mouse.c
    src/parser.c
    src/pen.c
    src/screen.c
    src/state.c
    src/unicode.c
    src/vterm.c
)
set_target_properties(qalam_vterm PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_include_directories(qalam_vterm PUBLIC include PRIVATE src)
if(MINGW)
    # libvterm marks internals hidden, which PE/COFF has no notion of.
    target_compile_options(qalam_vterm PRIVATE -Wno-attributes)
endif()
