# Anzeige ueber das OSSC.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/basis/ossc.cpp")
    set(MR_OSSC "basis/ossc.cpp")
else()
    set(MR_OSSC "basis/ossc_leer.cpp")
endif()
# Erweiterung des Kopierprogramms, ohne Angabe leer.
if(DEFINED MR_ZUSATZ_DATEI)
    set(MR_ZUSATZ "${MR_ZUSATZ_DATEI}")
else()
    set(MR_ZUSATZ "megaraw/zusatz_leer.cpp")
endif()

idf_component_register(
    SRCS
        "app_main.cpp"
        "basis/app_leer.cpp"
        "basis/buchung.cpp"
        "basis/geraete.cpp"
        "basis/http_esp.cpp"
        "basis/konsole.cpp"
        "basis/krypto.cpp"
        "basis/led_rgb.cpp"
        "basis/leitung.cpp"
        "basis/neustart.cpp"
        "${MR_OSSC}"
        "basis/portal.cpp"
        "basis/selbstupdate.cpp"
        "basis/wlan.cpp"
        "basis/zugang.cpp"
        "rawturn/modul_rawturn.cpp"
        "rawturn/core/mailbox.cpp"
        "rawturn/core/protocol.cpp"
        "rawturn/core/ra.cpp"
        "rawturn/core/setup.cpp"
        "megaraw/modul_megaraw.cpp"
        "megaraw/auswerter.cpp"
        "megaraw/ed_usb.cpp"
        "megaraw/hook_copy.cpp"
        "${MR_ZUSATZ}"
        "megaraw/json.cpp"
        "megaraw/md_romread_esp.cpp"
        "megaraw/md_snoop_esp.cpp"
        "megaraw/ra_cache.cpp"
        "megaraw/ra_client.cpp"
        "megaraw/ra_engine.cpp"
        "megaraw/ra_network_esp.cpp"
        "megaraw/richpresence.cpp"
        "rawnes/modul_rawnes.cpp"
        "rawnes/n8_esp.cpp"
        "rawnes/ConditionEngine.cpp"
        "auswertung/rc_adressen.c"
        "auswertung/luecke.cpp"
        "auswertung/satz_auswertung.cpp"
        "auswertung/praesenz.cpp"
        "rawsnes/modul_rawsnes.cpp"
        "rawsnes/fxpak_esp.cpp"
        "rawsnes/fxpak_protokoll.cpp"
        "rawsnes/snes_kopf.cpp"
        "rawsnes/snes_speicher.cpp"
        "rawsnes/ConditionEngine.cpp"
        "dreamraw/modul_dreamraw.cpp"
        "dreamraw/core/dcprotokoll.cpp"
    INCLUDE_DIRS "." "auswertung" "rawturn" "megaraw" "dreamraw"
    REQUIRES rcheevos app_update esp_app_format esp_wifi esp_netif esp_event nvs_flash esp_http_client
             esp-tls mbedtls lwip esp_driver_rmt esp_driver_gpio esp_timer
             esp_http_server esp_driver_uart espcoredump
)

# Build-Kennung: hochgezaehlte Nummer (bei jeder Aenderung erhoehen) und ein
# Fingerabdruck ueber alle Quelldateien. Im Zweifel gilt der Fingerabdruck.
# Erscheint als erste Zeile beim Start und im Einrichtungswerkzeug.
set(MR_BUILD 182)
# Enthaltene Werkzeuge (Bits wie basis/zugang.h: MEGA 1, DREAM 2, TURN 4, SNES 8,
# NES 16). Voreinstellung: alle.
if(NOT DEFINED MR_MODULE_ENTHALTEN)
    set(MR_MODULE_ENTHALTEN 0x1F)
endif()
file(GLOB_RECURSE MR_QUELLEN CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_LIST_DIR}/*.cpp" "${CMAKE_CURRENT_LIST_DIR}/*.c" "${CMAKE_CURRENT_LIST_DIR}/*.h")
if(DEFINED MR_ZUSATZ_DATEI)
    list(APPEND MR_QUELLEN "${MR_ZUSATZ}")
endif()
list(SORT MR_QUELLEN)
set(MR_ALLES "")
foreach(f ${MR_QUELLEN})
    file(MD5 "${f}" h)
    string(APPEND MR_ALLES "${h}")
endforeach()
string(MD5 MR_FP "${MR_ALLES}")
string(SUBSTRING "${MR_FP}" 0 8 MR_FP)
target_compile_definitions(${COMPONENT_LIB} PRIVATE MR_BUILD=${MR_BUILD}
                           MR_FINGERABDRUCK="${MR_FP}" MR_MODULE_ENTHALTEN=${MR_MODULE_ENTHALTEN})
