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

## 可选媒体组件

- [cubee-ai-cores3 · eb9b34bdd1524a1f00d42f1430986d26010ab76e](https://github.com/cubeeAi/cubee-ai-cores3/tree/eb9b34bdd1524a1f00d42f1430986d26010ab76e) 的应用层为 MIT。复用了语音响应与控制协议代码，并修改为支持产品自选输入能力、匹配已完成输出的排空、深度预检和错误处理。板级供电、音频时钟、Opus 参数和媒体回调适配参考同一版本。硬件接口参考 [M5Stack CoreS3](https://docs.m5stack.com/en/core/CoreS3)。
- `tools/prepare_livekit.py` 从上述提交原样导出三个配套库，保留各自许可与声明。包括 [LiveKit ESP32 SDK 0.3.11](https://github.com/livekit/client-sdk-esp32/tree/fbf09edf27a504d82119f730a35bf00fa287f7c1) 的 CoreS3 音频补丁版（Apache-2.0）、[av_render 1.0.0 和 media_lib_utils 0.9.0](https://github.com/cubeeAi/cubee-ai-cores3/tree/eb9b34bdd1524a1f00d42f1430986d26010ab76e/third_party) 的配套补丁版（Espressif Modified MIT，仅限乐鑫产品）。源码缓存不随 SDK 提交。注册表同名同版本的组件不含这些补丁。
- 乐鑫组件从 [ESP Component Registry](https://components.espressif.com/) 获取。[esp_codec_dev 1.6.2](https://components.espressif.com/components/espressif/esp_codec_dev/versions/1.6.2)、[esp32-camera 2.2.0](https://components.espressif.com/components/espressif/esp32-camera/versions/2.2.0) 和 esp_websocket_client 1.8.0 为 Apache-2.0。[esp-sr 2.4.7](https://components.espressif.com/components/espressif/esp-sr/versions/2.4.7) 的 AEC 与 WebRTC VAD 受 Espressif MIT 许可限制，示例不使用 WakeNet 或其他唤醒模型。
- [esp_capture 1.0.2](https://components.espressif.com/components/espressif/esp_capture/versions/1.0.2)、gmf_audio 1.0.1~1、esp_audio_codec 2.5.0、esp_audio_effects 1.3.0~1、esp_peer 1.5.8 和 media_lib_sal 0.9.3 使用 Espressif Modified MIT，限乐鑫产品。[livekit/nanopb 0.4.9~3](https://components.espressif.com/components/livekit/nanopb) 使用 zlib 许可。完整传递依赖以消费工程的 `dependencies.lock` 和各组件所附许可为准。

以下保留 CoreS3 应用层 MIT 声明。

```text
MIT License

Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd.
Copyright (c) 2025 Project Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

```
