# 日志分区由产品指定。组件不改变产品分区表，也不持有 MQTT 客户端。
# IDF 6 将 json 移至组件注册表，5.5.3 使用框架内置实现。
set(cubee_json json)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(cubee_json espressif__cjson)
endif()
idf_component_register(SRCS "src/cubee_log.c" "src/cubee_log_store.c"
                       INCLUDE_DIRS "include" REQUIRES ${cubee_json} esp_partition PRIV_REQUIRES esp_hw_support)
