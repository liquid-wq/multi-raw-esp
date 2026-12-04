cmake_minimum_required(VERSION 3.22)

# rcheevos (MIT): components/rcheevos, Quelltext in deps/rcheevos.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")

# Build-Nummer (main/CMakeLists.txt, MR_BUILD) auch als Programmversion: sie
# steht dann in der Firmware-Datei selbst (esp_app_desc_t), und das
# Einrichtungswerkzeug liest sie von dort statt aus einer zweiten Quelle.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/main/CMakeLists.txt" MR_ZEILE REGEX "^set\\(MR_BUILD [0-9]+\\)")
string(REGEX REPLACE "^set\\(MR_BUILD ([0-9]+)\\)" "\\1" PROJECT_VER "${MR_ZEILE}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(multi_raw_esp)
