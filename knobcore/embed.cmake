# embed.cmake – eine Textdatei als C-Array einbetten (für Gerät, Simulator und Tests gleich).
#
#   sk_embed(<eingabe> <ausgabe.c> <name>)  →  const unsigned char name[]; const size_t name_len;
#
# Läuft beim Konfigurieren; ändert sich die Eingabe, konfiguriert CMake beim nächsten Bauen neu.
# Die Ausgabe wird nur geschrieben, wenn sich etwas geändert hat (sonst würde jedes Mal neu übersetzt).
function(sk_embed in out name)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${in}")
  file(READ "${in}" hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
  set(text "/* erzeugt aus ${name} (embed.cmake), nicht bearbeiten */\n#include <stddef.h>\n")
  string(APPEND text "const unsigned char ${name}[] = {${bytes}0x00};\n")
  string(APPEND text "const size_t ${name}_len = sizeof ${name} - 1;\n")
  set(old "")
  if(EXISTS "${out}")
    file(READ "${out}" old)
  endif()
  if(NOT old STREQUAL text)
    file(WRITE "${out}" "${text}")
  endif()
endfunction()
