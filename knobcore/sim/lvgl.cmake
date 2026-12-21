# lvgl.cmake – LVGL für PC-Builds (Simulator). Teil von KnobCore, damit alle Apps denselben Stand nutzen.
#
# LVGL gehört nicht ins Repo. CMake lädt beim ersten Konfigurieren genau diesen Stand (LVGL 9.6) von GitHub
# in den Build-Ordner. Wer schon eine Kopie hat: -DKNOB_LVGL_DIR=/pfad/zu/lvgl. Auf dem Gerät kommt LVGL
# über den Komponenten-Manager (knobcore/idf_component.yml).
include_guard(GLOBAL)
if(TARGET lvgl)
  return()
endif()

set(KNOB_LVGL_COMMIT e6a0df58de371b0dade6951a13217c0b7126ee4c)
set(KNOB_LVGL_DIR "" CACHE PATH "Optional: vorhandener LVGL-Quellordner (Stand ${KNOB_LVGL_COMMIT})")

set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_LIST_DIR}/lv_conf.h" CACHE PATH "" FORCE)
find_package(Python3 COMPONENTS Interpreter REQUIRED) # LVGL liest lv_conf.h mit einem Python-Skript
set(LV_BUILD_SET_CONFIG_OPTS ON CACHE BOOL "" FORCE)

if(KNOB_SIM_PROF) # Messzähler (sim_prof.h) über lv_conf.h
  add_compile_definitions(KNOB_SIM_PROF)
  include_directories("${CMAKE_CURRENT_LIST_DIR}")
endif()

if(KNOB_LVGL_DIR AND EXISTS "${KNOB_LVGL_DIR}/CMakeLists.txt")
  message(STATUS "LVGL aus ${KNOB_LVGL_DIR}")
  add_subdirectory("${KNOB_LVGL_DIR}" "${CMAKE_BINARY_DIR}/lvgl")
else()
  include(FetchContent)
  message(STATUS "LVGL ${KNOB_LVGL_COMMIT} (wird beim ersten Mal geladen)")
  FetchContent_Declare(lvgl URL https://github.com/lvgl/lvgl/archive/${KNOB_LVGL_COMMIT}.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(lvgl)
endif()
