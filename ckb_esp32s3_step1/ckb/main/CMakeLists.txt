idf_component_register(
    SRCS "main.c" "usb_descriptors.c" "hid_transport.c"
    INCLUDE_DIRS "."
    REQUIRES driver
)
