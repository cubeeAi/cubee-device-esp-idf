# 离线页面随选配组件链接，无外部脚本或图片。
# IDF 6 将 json 移至组件注册表，5.5.3 使用框架内置实现。
set(cubee_json json)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(cubee_json espressif__cjson)
endif()
idf_component_register(SRCS "src/portal.c" "src/form.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_event esp_http_server esp_wifi esp_netif lwip ${cubee_json} esp_timer
    EMBED_TXTFILES "cubee_setup.html")
