# 离线页面随选配组件链接，无外部脚本或图片。
idf_component_register(SRCS "src/portal.c" "src/form.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_event esp_http_server esp_wifi esp_netif lwip json esp_timer
    EMBED_TXTFILES "cubee_setup.html")
