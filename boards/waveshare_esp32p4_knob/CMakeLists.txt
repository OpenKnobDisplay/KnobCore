# waveshare_esp32p4_knob – KnobCore auf dem Waveshare ESP32-P4-Knob-Touch-AMOLED-1.75 (nur ESP-IDF).
#
# knob_start() (knob_main.h) startet eine App: Display, Oberfläche mit ihrem Modul, Eingaben, WLAN,
# Uhrzeit, Update und Wächter. Die App liefert nur Modul, Namen und ihren eigenen Start.
# Display und Touch, Drehring, Gehäusetaste, Lagesensor, Akku (AXP2101), Takt und Energiesparen, WLAN über
# den Funk-Coprozessor, Update über WLAN, Einstellungen im NVS, Uhrzeit. Die Hardware-Beschreibung (Pins,
# I2C, Display, Touch …) kommt aus der Board-Beschreibung von Waveshare (Komponente waveshare_boards);
# der Board Manager von Espressif erzeugt daraus beim Konfigurieren C-Tabellen, sk_board.c greift über
# Gerätenamen darauf zu. Ein anderes Gerät bekommt einen eigenen Ordner unter boards/.

set(SK_BOARD_NAME "esp32_p4_knob_touch_amoled_1_75")
set(board_srcs knob_main.c sk_board.c sk_button.c sk_imu.c sk_irqwatch.c sk_knob.c sk_lv_mem.c sk_ota.c sk_panel_init.c
               sk_periph.c sk_plog.c sk_pm.c sk_power.c sk_powerlog.c sk_profile.c sk_realloc.c sk_settings.c
               sk_time.c sk_wifi.c)
set(board_includes .)

# Beim ersten Durchlauf („early expansion“) liest ESP-IDF nur die Abhängigkeiten; erst im zweiten
# Durchlauf sind die Ordner der geladenen Komponenten bekannt.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
  idf_component_get_property(boards_dir waveshare__waveshare_boards COMPONENT_DIR)
  idf_component_get_property(bmgr_dir espressif__esp_board_manager COMPONENT_DIR)
  set(board_dir "${boards_dir}/boards/${SK_BOARD_NAME}")
  set(gen_root "${CMAKE_BINARY_DIR}/sk_board")
  set(gen_dir "${gen_root}/components/gen_bmgr_codes")

  # Neu erzeugen, wenn sich die Board-Beschreibung ändert
  file(GLOB board_inputs CONFIGURE_DEPENDS "${board_dir}/*.yaml" "${board_dir}/*.board")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${board_inputs})
  file(MAKE_DIRECTORY "${gen_root}")
  idf_build_get_property(python PYTHON)
  execute_process(
    COMMAND ${python} "${bmgr_dir}/gen_bmgr_config_codes.py"
            -b "${board_dir}" --project-dir "${gen_root}"
            --skip-sdkconfig-check --log-level WARNING
    RESULT_VARIABLE gen_result
    OUTPUT_VARIABLE gen_output
    ERROR_VARIABLE gen_output)
  if(NOT gen_result EQUAL 0)
    message(FATAL_ERROR "Board Manager: Tabellen konnten nicht erzeugt werden:\n${gen_output}")
  endif()
  file(GLOB gen_srcs "${gen_dir}/*.c")
  list(APPEND board_srcs ${gen_srcs} "${board_dir}/setup_device.c")
  list(APPEND board_includes "${gen_dir}")
endif()

# Schriften (Inter, knobcore/fonts) werden eingebettet. Im Programm heißen sie dann
# _binary_Inter_Regular_ttf_start/_end (Anfang und Ende im Speicher).
set(font_dir "${CMAKE_CURRENT_LIST_DIR}/../../fonts")

idf_component_register(
  SRCS ${board_srcs}
  INCLUDE_DIRS ${board_includes}
  EMBED_FILES "${font_dir}/Inter-Light.ttf" "${font_dir}/Inter-Regular.ttf"
              "${font_dir}/Inter-SemiBold.ttf" "${font_dir}/Inter-Bold.ttf"
  REQUIRES knobcore esp_board_manager esp_codec_dev esp_lcd esp_lcd_touch esp_lvgl_adapter
           esp_driver_i2c esp_driver_i2s lvgl
  PRIV_REQUIRES esp_lcd_co5300 esp_lcd_touch_cst9217 esp-extconn esp_wifi esp_netif esp_event
                nvs_flash esp_timer pthread app_update esp_app_format esp_https_ota esp_http_client mbedtls
                esp_driver_gpio esp_driver_ledc esp_driver_gptimer esp_pm lwip esp_system)

# Der Board Manager findet die erzeugten Tabellen über Linker-Abschnitte. Ohne WHOLE_ARCHIVE
# würfe der Linker sie als „unbenutzt“ weg.
idf_component_set_property(${COMPONENT_NAME} WHOLE_ARCHIVE TRUE)

# realloc() firmwareweit über sk_realloc.c: große Blöcke nicht unter der Heap-Sperre kopieren
# (sonst lange Interruptsperren → rotes Aufblitzen). -u holt die Funktion sicher aus der Bibliothek.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=realloc" "-u __wrap_realloc")

# Panel dunkel einschalten (sk_panel_init.c): eigene Init-Befehle mit Helligkeit 0 statt voll
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_lcd_new_panel_co5300")
