idf_component_register(SRCS "main.c" "processing.c" "../../product/main/main.c" INCLUDE_DIRS "." PRIV_REQUIRES esp_event esp_netif esp_wifi nvs_flash mqtt cubee_session esp_timer)
target_compile_definitions(${COMPONENT_LIB} PRIVATE CUBEE_PRODUCT_HOOKS)
