# knobcore – Kern für Apps auf dem Drehknopf mit rundem Display (künftig eigenes Repo KnobCore).
#
#   base/   Zeit, Warten, eigene Adressen (PC und ESP32-P4)
#   i18n/   Sprachauswahl, Übersetzungen aus gettext-Dateien
#   setup/  WLAN-Verbindung, Einrichtung übers Handy, Update-Logik
#   ui/     Rahmen der Oberfläche, Bausteine, Glas-Design, Einstellungen (LVGL)
#   fonts/  Schrift Inter (OFL), auf dem Gerät eingebettet (_binary_Inter_*_ttf_start/_end)
#   tools/  i18n.py (Sprachdateien)
#
# Daneben im Repo: boards/<gerät> (je Gerät eine ESP-IDF-Komponente: Display, Touch, Drehring, Akku,
# WLAN, OTA …) und components/esp-extconn (angepasste Kopie für den Funk-Coprozessor).
#
# Der Kern kennt keine App. Eine App hängt sich als Modul ein (ui/include/ui_module.h).
#
# Unter ESP-IDF eine einzige Komponente. Am PC (Simulator, Tests) einzelne Bibliotheken:
# knob_base, knob_i18n, knob_setup und, wenn LVGL da ist, knob_ui.
#
# Übersetzungen: der Kern bringt seinen Katalog mit (lang/*.po), jede App ihren eigenen. Beim Bauen werden
# alle zu einer Tabelle je Sprache zusammengeführt (tools/i18n.py). Wo die Kataloge der Apps herkommen:
#   - ESP-IDF: von selbst aus dem Ordner lang/ jeder Komponente (z. B. soknob_ui/lang), auch geladener.
#   - PC: knob_add_lang(<ordner>) nach dem Laden des Kerns (Simulator mehrerer Apps: je App einmal).
#   - beide: KNOB_APP_LANG_DIR (Liste) vor add_subdirectory bzw. vor project(), z. B. für Host-Tests.

include("${CMAKE_CURRENT_LIST_DIR}/embed.cmake")
set(KC "${CMAKE_CURRENT_LIST_DIR}")

set(KNOB_INCLUDES base/include i18n/include setup/include ui/include)

# ESP-IDF liest jede Komponente zuerst im Skriptmodus, nur um die Abhängigkeiten zu sammeln
# („early expansion“). Dort gibt es weder Globbing mit CONFIGURE_DEPENDS noch eigene Befehle.
if(ESP_PLATFORM AND CMAKE_BUILD_EARLY_EXPANSION)
  idf_component_register(INCLUDE_DIRS ${KNOB_INCLUDES}
    REQUIRES lvgl lwip pthread esp_timer esp_netif
    PRIV_REQUIRES esp_driver_ppa esp_mm)
  return()
endif()

# --- Übersetzungen: tools/i18n.py erzeugt beim Bauen knob_lang_gen.c aus den .po-Dateien
file(GLOB KNOB_LANG_PO CONFIGURE_DEPENDS "${KC}/lang/*.po")
set(KNOB_LANG_DIRS ${KNOB_APP_LANG_DIR})
if(ESP_PLATFORM)
  idf_build_get_property(knob_comps BUILD_COMPONENTS)
  foreach(c IN LISTS knob_comps)
    idf_component_get_property(c_dir ${c} COMPONENT_DIR)
    if(c_dir AND NOT c_dir STREQUAL KC AND IS_DIRECTORY "${c_dir}/lang")
      list(APPEND KNOB_LANG_DIRS "${c_dir}/lang")
    endif()
  endforeach()
endif()
foreach(d IN LISTS KNOB_LANG_DIRS)
  file(GLOB KNOB_APP_PO CONFIGURE_DEPENDS "${d}/*.po")
  list(APPEND KNOB_LANG_PO ${KNOB_APP_PO})
endforeach()
list(REMOVE_DUPLICATES KNOB_LANG_PO)
# PC: Kataloge, die knob_add_lang() erst nach diesem Punkt meldet (Eigenschaft des Ziels knob_i18n)
set(KNOB_LANG_LATE "")
if(NOT ESP_PLATFORM)
  set(KNOB_LANG_LATE "$<TARGET_PROPERTY:knob_i18n,KNOB_APP_PO>")
endif()
set(KNOB_I18N_TOOL "${KC}/tools/i18n.py")
set(KNOB_I18N_GEN "${CMAKE_CURRENT_BINARY_DIR}/knob_lang_gen.c")
if(NOT Python3_EXECUTABLE)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()
add_custom_command(
  OUTPUT "${KNOB_I18N_GEN}"
  COMMAND "${Python3_EXECUTABLE}" "${KNOB_I18N_TOOL}" gen "${KNOB_I18N_GEN}" ${KNOB_LANG_PO} ${KNOB_LANG_LATE}
  DEPENDS ${KNOB_LANG_PO} ${KNOB_LANG_LATE} "${KNOB_I18N_TOOL}"
  COMMENT "Sprachdateien übersetzen (lang/xx.po)"
  COMMAND_EXPAND_LISTS
  VERBATIM)

# --- Einrichtungsseite als C-Array
set(KNOB_SETUP_PAGE "${CMAKE_CURRENT_BINARY_DIR}/sk_setup_page.c")
sk_embed("${KC}/setup/web/setup.html" "${KNOB_SETUP_PAGE}" sk_setup_page)

set(KNOB_I18N_SRCS "${KC}/i18n/sk_i18n.c" "${KNOB_I18N_GEN}")
set(KNOB_SETUP_SRCS "${KC}/setup/sk_setup_core.c" "${KC}/setup/sk_net.c" "${KC}/setup/sk_setup_srv.c"
    "${KC}/setup/sk_update.c" "${KNOB_SETUP_PAGE}")
file(GLOB KNOB_UI_SRCS "${KC}/ui/*.c")

if(ESP_PLATFORM)
  idf_component_register(
    SRCS "${KC}/base/sk_platform_esp.c" ${KNOB_I18N_SRCS} ${KNOB_SETUP_SRCS} ${KNOB_UI_SRCS}
    INCLUDE_DIRS ${KNOB_INCLUDES}
    LDFRAGMENTS knob_extram.lf # statische Variablen der Oberfläche ins PSRAM
    EMBED_FILES "${KC}/fonts/Inter-Light.ttf" "${KC}/fonts/Inter-Regular.ttf"
                "${KC}/fonts/Inter-SemiBold.ttf" "${KC}/fonts/Inter-Bold.ttf"
    REQUIRES lvgl lwip pthread esp_timer esp_netif
    PRIV_REQUIRES esp_driver_ppa esp_mm) # ui_widgets.c nutzt LVGL-Interna; mit PPA binden die driver/ppa.h und esp_cache.h ein
  return()
endif()

# --- PC: einzelne Bibliotheken
set(KNOB_WARN -Wall -Wextra -Wno-unused-parameter)
find_package(Threads REQUIRED)

add_library(knob_base STATIC "${KC}/base/sk_platform_posix.c")
target_include_directories(knob_base PUBLIC "${KC}/base/include")
target_link_libraries(knob_base PUBLIC Threads::Threads)

add_library(knob_i18n STATIC ${KNOB_I18N_SRCS})
target_include_directories(knob_i18n PUBLIC "${KC}/i18n/include")
set_property(TARGET knob_i18n PROPERTY KNOB_APP_PO "")

# Übersetzungen einer App anmelden (Ordner mit xx.po), nach dem Laden des Kerns; unter ESP-IDF unnötig
function(knob_add_lang dir)
  file(GLOB po CONFIGURE_DEPENDS "${dir}/*.po")
  set_property(TARGET knob_i18n APPEND PROPERTY KNOB_APP_PO ${po})
endfunction()

add_library(knob_setup STATIC ${KNOB_SETUP_SRCS})
target_include_directories(knob_setup PUBLIC "${KC}/setup/include")
target_link_libraries(knob_setup PUBLIC knob_base)

foreach(t knob_base knob_i18n knob_setup)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${t} PRIVATE ${KNOB_WARN})
  endif()
endforeach()

# Simulator (SDL): KNOB_SIM=ON lädt LVGL (sim/lvgl.cmake) und baut den Rahmen knob_sim (knob_sim.h)
option(KNOB_SIM "PC-Simulator mit LVGL und SDL bauen" OFF)
option(KNOB_SIM_PROF "Mess-Build des Simulators (LVGL-Messzähler, sim_prof.c)" OFF)
if(KNOB_SIM)
  include("${KC}/sim/lvgl.cmake")
endif()

# Oberfläche nur, wenn LVGL da ist (der Simulator ja, die Host-Tests nicht)
if(TARGET lvgl)
  add_library(knob_ui STATIC ${KNOB_UI_SRCS})
  target_include_directories(knob_ui PUBLIC "${KC}/ui/include")
  target_link_libraries(knob_ui PUBLIC lvgl knob_i18n knob_setup knob_base m)
endif()

if(KNOB_SIM)
  add_library(knob_sim STATIC "${KC}/sim/knob_sim.c" "${KC}/sim/sim_net.c")
  if(KNOB_SIM_PROF)
    target_sources(knob_sim PRIVATE "${KC}/sim/sim_prof.c")
  endif()
  target_include_directories(knob_sim PUBLIC "${KC}/sim")
  target_link_libraries(knob_sim PUBLIC knob_ui lvgl m Threads::Threads)
  target_compile_definitions(knob_sim PRIVATE KNOB_FONT_DIR="${KC}/fonts")

  # Grenzprüfung: der ganze Kern allein gebunden (ohne App). Ruft er etwas aus einer App auf, fehlt ein
  # Symbol und der Bau bricht ab. (Bei normalen Bibliotheken findet der Linker unter macOS Symbole in allen
  # Bibliotheken, egal in welcher Reihenfolge; deshalb WHOLE_ARCHIVE.)
  add_executable(knob_check "${KC}/sim/knob_check.c")
  target_link_libraries(knob_check PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,knob_ui,knob_setup,knob_i18n,knob_base>"
    lvgl m Threads::Threads)
endif()
