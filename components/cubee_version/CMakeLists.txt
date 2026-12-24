# 只读取当前运行分区，不初始化升级状态或网络。
# IDF 6 将 json 移至组件注册表，5.5.3 使用框架内置实现。
set(cubee_json json)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(cubee_json espressif__cjson)
endif()
idf_component_register(SRCS "src/version.c" INCLUDE_DIRS "include"
    REQUIRES ${cubee_json}
    PRIV_REQUIRES app_update bootloader_support esp_hw_support esp_partition mbedtls)
