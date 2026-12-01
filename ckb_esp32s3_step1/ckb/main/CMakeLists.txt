idf_component_register(
    SRCS "main.c" "usb_descriptors.c" "hid_transport.c" "matrix.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_timer
)

# Debug build: idf.py ... -DCKB_NO_USB=1  (TinyUSB is not started, logs go to USB-Serial/JTAG)
if(CKB_NO_USB)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CKB_NO_USB=1)
endif()
