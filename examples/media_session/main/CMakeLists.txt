idf_component_register(SRCS "main.c" "../../common/cores3_bus.c" PRIV_INCLUDE_DIRS "../../common"
    PRIV_REQUIRES esp_driver_i2c esp_timer)
