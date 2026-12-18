# 来源与许可

本项目使用 [Apache License 2.0](LICENSE)。保留上游声明。下列文件在提取时进行了修改。

- [deskpetv1 · 4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c](https://github.com/cubeeAi/deskpetv1/tree/4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c) 使用 Apache-2.0。`network_recovery.h/.cpp` 和 `tests/recovery.cpp` 基于其恢复模块和单元测试，调整了命名空间、依赖和首次失败退避，测试仅保留恢复相关场景。
- `device.cpp`、`protocol.cpp` 参考同一版本的 `main/services/mqtt_protocol.cpp` 和 `main/services/ota/deskbuddy_ota_protocol.c`，重写了组包所有权、数值预检、命令路由、回执确认与恢复。未引入 OTA 信任材料、业务配置或设备身份。
- 构建使用 [Espressif ESP-IDF v5.5.3](https://github.com/espressif/esp-idf/tree/v5.5.3)。框架和子组件保留各自许可，未随本仓库复制。主机测试链接其中的 [cJSON](https://github.com/DaveGamble/cJSON/tree/c859b25da02955fef659d658b8f324b5cde87be3)（MIT），低延迟配置针对其 [ESP-MQTT](https://github.com/espressif/esp-mqtt/tree/6af4446a48ea7fa54948edc4e62277ed70abb6e1)。

## 可选组件

- 同一 Apache-2.0 版本的 [deskpetv1 服务](https://github.com/cubeeAi/deskpetv1/tree/4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c/main/services)提供了 OTA 协议、验签、状态机、版本事实和网络诊断的基础。SDK 改为产品注入配置、单任务接单与安装、带会话票据的发布确认和独立版本组件。未包含产品信任公钥、设备凭据或升级包。
- [桌宠配网页面](https://github.com/cubeeAi/deskpetv1/blob/4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c/main/assets/wifi_setup.html)改为通用文案与异步试连反馈。服务端参考桌宠热点访问限制与 STA 清理方式，采用产品传入的持久化接口。
- [OTA 主机测试](https://github.com/cubeeAi/deskpetv1/tree/4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c/tests/ota)及运行脚本改用合成身份、SDK 适配器和新的故障场景。测试依赖 IDF 自带 mbedTLS 以及 IDF 的 Python 环境，验证时使用 [cryptography 44.0.3](https://github.com/pyca/cryptography/tree/44.0.3)（Apache-2.0 或 BSD-3-Clause）。外部库未复制到仓库。

- 双页面离线回归使用开发机的 [Playwright 1.62.1](https://github.com/microsoft/playwright/tree/v1.62.1)（Apache-2.0）和 Chromium。测试工具和浏览器不参与固件构建，未随 SDK 分发。

## v0.4.0 接入组件

出厂字段和 MQTT 适配按 [deskpetv1](https://github.com/cubeeAi/deskpetv1/blob/4d4ee5ee0cd9b3bfb8cee87566c201483932dc8c/main/services/app_services.cpp)、[小夜灯](https://github.com/cubeeAi/esp32-light-red/blob/496bcbb6675b21362eb0c90281c1086516981b88/main/night_light_device.c) 与[赛博鱼缸](https://github.com/cubeeAi/cubee-aquarium/blob/828a136cc1c4a9374fcee328119c5a925ecb4b47/esp-idf/main/reef_mqtt.cpp)的接入方式重新实现。未复制产品凭据、历史端点、分区镜像或第三方库。模板和会话使用已有 ESP-IDF 5.5.3 依赖。
