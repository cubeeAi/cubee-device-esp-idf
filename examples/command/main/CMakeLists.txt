# 使用真实 ESP-MQTT 和 Wi-Fi 头文件编译可选的低延迟配置。
idf_component_register(SRCS "main.c" PRIV_REQUIRES mqtt esp_wifi)
