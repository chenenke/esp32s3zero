idf_component_register(
    SRCS "st7789.c" "font.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_spi esp_driver_gpio
)