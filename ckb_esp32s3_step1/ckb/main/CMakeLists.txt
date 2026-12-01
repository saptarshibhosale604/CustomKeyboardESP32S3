idf_component_register(
    SRCS "main.c" "usb_descriptors.c" "hid_transport.c" "matrix.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_timer
)
