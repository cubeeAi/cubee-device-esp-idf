idf_component_register(SRCS "cores3.c" "../cores3_bus.c" PRIV_INCLUDE_DIRS ".." INCLUDE_DIRS "include"
    REQUIRES cubee_board PRIV_REQUIRES esp_driver_i2c esp_driver_i2s)
