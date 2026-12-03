idf_component_register(
    SRCS "main.c" "usb_descriptors.c" "hid_transport.c" "matrix.c" "engine.c" "engine_core.c" "mouse_core.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_timer bt esp_hid nvs_flash
)

# Debug build: idf.py ... -DCKB_NO_USB=1  (TinyUSB is not started, logs go to USB-Serial/JTAG)
if(CKB_NO_USB)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CKB_NO_USB=1)
endif()

# Keymap generation + validation (Phase 3).
# Runs tools/gen_keymap.py at configure time: a data error in the Pi sources (layers.py, combos.py,
# keyboard_keys.py, media_keys.py) fails the build, otherwise main/keymap_generated.h is refreshed.
# If the generator cannot run (reference sources not found, no python) the committed header is used
# as is and only a warning is printed.  Skip entirely with: idf.py -DCKB_REGEN_KEYMAP=OFF build
option(CKB_REGEN_KEYMAP "Regenerate and validate main/keymap_generated.h at configure time" ON)
if(CKB_REGEN_KEYMAP AND NOT CMAKE_BUILD_EARLY_EXPANSION)
    idf_build_get_property(python PYTHON)
    if(NOT python)
        set(python python)
    endif()
    set(ckb_gen "${CMAKE_CURRENT_LIST_DIR}/../tools/gen_keymap.py")
    execute_process(
        COMMAND ${python} ${ckb_gen} --out ${CMAKE_CURRENT_LIST_DIR}/keymap_generated.h
        RESULT_VARIABLE ckb_gen_rc
        OUTPUT_VARIABLE ckb_gen_out
        ERROR_VARIABLE ckb_gen_err)
    # re-run CMake when the generator or any of its source files changes
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ckb_gen}")
    string(REGEX MATCHALL "ckb-keymap-source: [^\r\n]+" ckb_gen_srcs "${ckb_gen_out}")
    foreach(ckb_line IN LISTS ckb_gen_srcs)
        string(REPLACE "ckb-keymap-source: " "" ckb_file "${ckb_line}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ckb_file}")
    endforeach()
    if(ckb_gen_rc STREQUAL "0")
        message(STATUS "keymap: keymap_generated.h generated and validated")
    elseif(ckb_gen_rc STREQUAL "1")
        message(FATAL_ERROR "keymap validation failed (tools/gen_keymap.py):\n${ckb_gen_out}${ckb_gen_err}")
    else()
        message(WARNING "keymap generator not run (rc=${ckb_gen_rc}), using the committed keymap_generated.h:\n${ckb_gen_out}${ckb_gen_err}")
    endif()
endif()
