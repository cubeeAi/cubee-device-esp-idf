# Cubee ESP32 设备接入 SDK

面向 ESP-IDF 的 C SDK，用于将 ESP32 设备接入 Cubee 平台。SDK 提供设备身份读取、MQTT 会话、命令处理和回执，也可按需加入签名 OTA、Wi-Fi 配网和诊断能力。应用负责 Wi-Fi 配置、产品命令和硬件动作。

## 环境要求

支持 ESP32-C3、ESP32 和 ESP32-S3。下文使用 `v0.4.0` 和 ESP-IDF 5.5.3。安装并激活对应的工具链后，运行 `idf.py --version` 确认版本。参见 [ESP-IDF 5.5.3 安装指南](https://docs.espressif.com/projects/esp-idf/en/v5.5.3/esp32/get-started/index.html#installation)。

`main` 上的设备核心、会话、身份、版本、OTA、配网和日志组件也适配 ESP-IDF 6.1.0。`cubee_net_diag` 的依赖仍固定为 ESP-IDF 5.5.3。使用 6.1.0 或开发分支接口前，参阅[版本与迁移](docs/migration.md)。

## 快速开始

[普通命令示例](examples/command/main/main.c)用本地模拟消息演示 `writeProperty` 的接单、执行和完成回执。编译和运行示例无需 Cubee 账号、设备凭据或 MQTT 服务。

```bash
git clone --depth 1 --branch v0.4.0 https://github.com/cubeeAi/cubee-device-esp-idf.git
cd cubee-device-esp-idf/examples/command
idf.py set-target esp32c3
idf.py build
```

可以把 `esp32c3` 换成 `esp32` 或 `esp32s3`。在开发板上运行时，将 `PORT` 替换为串口名，例如 `COM3` 或 `/dev/ttyUSB0`。

```bash
idf.py -p PORT flash monitor
```

运行成功后，串口会打印以下一行。按 `Ctrl+]` 退出监视器。

```text
PASS C: ACCEPTED -> execute -> DONE -> delta
```

## 接入自己的工程

### 新建产品

在 SDK 根目录运行下列命令，生成并构建独立的 ESP-IDF 工程。默认模板包含只读身份、MQTT 会话和命令核心，分区表面向新建的 4 MiB 设备。

```bash
python tools/new_product.py ../my_device
cd ../my_device
idf.py set-target esp32c3
idf.py build
```

实际联网前，执行 `idf.py menuconfig`，在 `Cubee product` 中填写产品标识，准备匹配的出厂身份、MQTT 端点、授时服务器和 Wi-Fi 凭据，再注册产品命令。详见[新产品接入指南](docs/product.md)。

### 接入已有 ESP-IDF 工程

在应用组件的 `idf_component.yml`（通常是 `main/idf_component.yml`）中添加所需组件。下面使用 `cubee_device`，适合继续使用应用自己的 MQTT 客户端。

```yaml
dependencies:
  cubee_device:
    git: https://github.com/cubeeAi/cubee-device-esp-idf.git
    path: components/cubee_device
    version: "v0.4.0"
```

在应用工程根目录执行 `idf.py reconfigure`，确认 `dependencies.lock` 中的依赖来源和版本。多个 Cubee 组件应固定到同一个标签或提交。参见 [ESP-IDF Git 依赖语法](https://docs.espressif.com/projects/idf-component-manager/en/latest/reference/manifest_file.html#git-dependencies)。

- 继续使用自己的 MQTT 客户端时，按[协议核心接入指南](docs/client.md)接入命令路由、订阅和传输回执。
- 由 SDK 管理 MQTT 时，将上例的依赖名和路径末段改为 `cubee_session`。它会引入 `cubee_device`，负责 TLS、双订阅和重连。按[会话接入步骤](docs/product.md#4-在已有工程中单独使用会话)配置应用侧的事件与时钟。

## 组件

| 组件 | 用途 |
| --- | --- |
| [`cubee_device`](components/cubee_device/include/cubee_device.h) | 命令路由、去重、回执及恢复决策 |
| [`cubee_session`](components/cubee_session/include/cubee_session.h) | 管理 ESP-MQTT 会话，依赖 `cubee_device` |
| [`cubee_identity`](components/cubee_identity/include/cubee_identity.h) | 从只读出厂分区加载设备身份与端点 |
| [`cubee_version`](components/cubee_version/include/cubee_version.h) | 查询运行镜像和生成版本报告 |
| [`cubee_ota`](components/cubee_ota/include/cubee_ota.h) | 签名固件升级、进度上报和启动回滚，依赖 `cubee_version` |
| [`cubee_provisioning`](components/cubee_provisioning/include/cubee_provisioning.h) | 热点配网、试连和凭据保存回调 |
| [`cubee_net_diag`](components/cubee_net_diag/include/cubee_net_diag.h) | 记录掉线原因与恢复事件 |
| [`cubee_log`](components/cubee_log/include/cubee_log.h) | 实时诊断日志和离线补发，当前位于 `main` |

[选配组件指南](docs/optional.md)说明分区、配置与初始化要求。[组合示例](examples/optional/main/main.c)展示升级命令与 Wi-Fi 配网的接入方式。

### ESP32-S3 可选媒体组件

开发分支提供板级驱动、PCM 录放、LiveKit、AI 语音、媒体资源仲裁和摄像头。默认工程仍使用原有基础组件。参见[接入与资源预算](docs/optional.md#esp32-s3-媒体组件)、[生成媒体工程](docs/product.md#生成媒体工程)和[分阶段验证](docs/testing.md#媒体组件验证)。

- [CoreS3 本地录放](examples/local_audio/main/main.c)无需网络，可用 ESP-IDF 5.5.3 或 6.1。
- [LiveKit 语音](examples/livekit_voice/main/main.c)使用 ESP-IDF 6.1，构建前从 SDK 根目录运行 `python tools/prepare_livekit.py`。
- [摄像头与资源冲突](examples/media_session/main/main.c)在本地循环借还 GC0308 帧，不上传画面。

## 维护与许可

- [版本与迁移](docs/migration.md) · [本地验证](docs/testing.md)
- [Apache License 2.0](LICENSE) · [第三方声明](THIRD_PARTY_NOTICES.md)
