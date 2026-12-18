# 应用只处理产品 Wi-Fi、时钟和路由，依赖由组件清单解析。
idf_component_register(SRCS "main.c" PRIV_REQUIRES esp_event esp_netif esp_wifi nvs_flash mqtt)
