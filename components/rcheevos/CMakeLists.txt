# rcheevos (MIT), https://github.com/RetroAchievements/rcheevos
# Expected in deps/rcheevos next to this repository's main folder, or set
# RCHEEVOS_DIR when configuring.
if(NOT DEFINED RCHEEVOS_DIR)
    set(RCHEEVOS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../deps/rcheevos")
endif()
get_filename_component(RCHEEVOS_DIR "${RCHEEVOS_DIR}" ABSOLUTE)
if(NOT EXISTS "${RCHEEVOS_DIR}/include/rc_runtime.h")
    message(FATAL_ERROR "Missing: ${RCHEEVOS_DIR}")
endif()

# Runtime, server requests, MD5 and rc_client. Hashing of images is not
# needed: the checksum comes from the disc header, the mapper or the Dreamcast.
file(GLOB RC_SRCS
    "${RCHEEVOS_DIR}/src/rcheevos/*.c"
    "${RCHEEVOS_DIR}/src/rapi/*.c")
list(APPEND RC_SRCS
    "${RCHEEVOS_DIR}/src/rc_client.c"
    "${RCHEEVOS_DIR}/src/rc_compat.c"
    "${RCHEEVOS_DIR}/src/rc_util.c"
    "${RCHEEVOS_DIR}/src/rc_version.c"
    "${RCHEEVOS_DIR}/src/rhash/md5.c")

idf_component_register(
    SRCS ${RC_SRCS}
    INCLUDE_DIRS "${RCHEEVOS_DIR}/include" "${RCHEEVOS_DIR}/src/rhash"
    PRIV_INCLUDE_DIRS "${RCHEEVOS_DIR}/src" "${RCHEEVOS_DIR}/src/rcheevos"
)
target_compile_definitions(${COMPONENT_LIB} PUBLIC RC_DISABLE_LUA)
# uint32_t is unsigned long on Xtensa; rcheevos mixes it with unsigned int in
# one place (rc_validate.c). Same width, so only a warning.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-format -Wno-unused-variable
                       -Wno-unused-function -Wno-sign-compare
                       -Wno-error=incompatible-pointer-types)
# Source paths in messages (assert) without the folder on the build machine.
target_compile_options(${COMPONENT_LIB} PRIVATE "-fmacro-prefix-map=${RCHEEVOS_DIR}=rcheevos")
