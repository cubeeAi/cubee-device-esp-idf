# 来源与许可

本项目使用 [Apache License 2.0](LICENSE)。保留上游声明。下列文件在提取时进行了修改。

- [deskpetv1 · 4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c](https://github.com/cubeeAi/deskpetv1/tree/4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c) 使用 Apache-2.0。`network_recovery.h/.cpp` 和 `tests/recovery.cpp` 基于其恢复模块和单元测试，调整了命名空间、依赖和首次失败退避，测试仅保留恢复相关场景。
- `device.cpp`、`protocol.cpp` 参考同一版本的 `main/services/mqtt_protocol.cpp` 和 `main/services/ota/deskbuddy_ota_protocol.c`，重写了组包所有权、数值预检、命令路由、回执确认与恢复。未引入 OTA 信任材料、业务配置或设备身份。
- 构建使用 [Espressif ESP-IDF v5.5.3](https://github.com/espressif/esp-idf/tree/v5.5.3)。框架和子组件保留各自许可，未随本仓库复制。主机测试链接其中的 [cJSON](https://github.com/DaveGamble/cJSON/tree/c859b25da02955fef659d658b8f324b5cde87be3)（MIT），低延迟配置针对其 [ESP-MQTT](https://github.com/espressif/esp-mqtt/tree/6af4446a48ea7fa54948edc4e62277ed70abb6e1)。
