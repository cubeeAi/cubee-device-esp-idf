# 从空目录接入新产品

基础产品以 ESP-IDF 5.5.3 为例，目标为 ESP32-C3、ESP32 或 ESP32-S3。新工程可使用[生成器](../tools/new_product.py)，模板的网络入口见 [main.c](../examples/product/main/main.c)。如果已有 MQTT 客户端并计划继续使用，请参阅[协议核心接入指南](client.md)。

## 1. 生成工程

在 SDK 根目录运行以下命令。生成器只写新目录，不联网、不覆盖已有工程。构建时需要访问 GitHub 和已激活的 ESP-IDF 5.5.3 环境。

```bash
# 标准配置只引入身份读取、会话和会话依赖的普通命令核心。
python tools/new_product.py ../sensor

# 常供电桌面设备可显式启用低延迟配置，选配四项能力。
python tools/new_product.py ../desk --deskpet --with ota version net_diag provisioning
cd ../desk
idf.py set-target esp32c3
idf.py menuconfig
idf.py build
```

在 `Cubee product` 中填写预期的产品标识，或生成时传 `--product-key`。不要传入设备密钥、Wi-Fi 密码或生产凭据。产品标识未填、与出厂值不符或必要字段缺失时，模板保持离线。请把生成工程的 `dependencies.lock` 与工程一起管理。未选择媒体组件时 SDK 依赖只引用固定的 Git 标签，工程可独立移动。

| 选择 | 工程变化 | 产品还需接入 |
| --- | --- | --- |
| 默认 | `cubee_identity` + `cubee_session`，间接引入 `cubee_device` | 出厂数据、已有 STA 配置、产品命令 |
| `--deskpet` | 50 ms MQTT 读等待，启动和重建 STA 时应用 `WIFI_PS_NONE` | 确认常供电和功耗要求 |
| `--with version` | 运行镜像和版本报告 | 型号、摘要要求及发送时机 |
| `--with ota` | 自动带入版本组件、双应用槽、`ota_state` 和启动回滚选项 | 签名公钥、分区、自检、升级互斥和专项路由 |
| `--with net_diag` | 掉线与恢复记录 | 按产品物模型决定是否发送恢复事件 |
| `--with provisioning` | 嵌入式热点配网页面及试连 | 热点开启条件、凭据原子保存及停服 |

`--with` 可同时选择多项。选配组件只加入依赖和所需构建配置，应用显式调用后才运行。默认的[单槽表](../examples/product/partitions.csv)和 [OTA 双槽表](../examples/product/partitions_ota.csv)均用于**新建 4 MiB 产品**。请在首次量产前确定是否保留双槽。已有设备不能直接换表，模板未包含身份烧录、设备刷写或网络迁移。

### 生成媒体工程

媒体选项来自开发分支，尚未包含在 `v0.4.0` 中。生成器会把所选 SDK 源码、传递依赖和许可复制到独立工程，固定目标为 ESP32-S3。构建和搬移工程均不依赖原 SDK 目录。请在干净的 SDK 工作树中生成产品并记录源码提交，更新 SDK 时一并更新这些组件。

```bash
# 仅引入通用录放和板级接口，产品自行提供驱动。
python tools/new_product.py ../recorder --with audio

# 在 ESP-IDF 6.1 环境构建语音产品，也可独立选用 rtc。
python tools/new_product.py ../talker --with voice media_session camera
cd ../talker
python tools/prepare_livekit.py
idf.py build
```

| `--with` 选项 | 自动加入 | 应用负责 |
| --- | --- | --- |
| `board` | 板级接口 | 确定引脚、总线和驱动生命周期 |
| `audio` | board | 采集与播放调度，按需注入 AEC、VAD |
| `rtc` | board、LiveKit 媒体栈 | 可信凭证、媒体帧及连接轮询 |
| `voice` | audio、rtc、board，复用原有 session | 转发响应、启动交互、轮询和退出 |
| `media_session` | board | 按业务申请资源，转发携带租约的回调 |
| `camera` | board | 传感器驱动、格式、分辨率和消费者 |

`rtc` 和 `voice` 需要 IDF 6.1，和限定 IDF 5.5.3 的 `net_diag` 同选会在建目录前报错。RTC 模板使用 16 MiB Flash、Quad PSRAM、16 KiB 主任务栈和[专用配置](../profiles/rtc.defaults)，选 OTA 时分配两个 0x7e0000 字节的槽。其他组合沿用 4 MiB 模板。分区表仅适用于新工程，已有设备需单独核对只读身份的偏移、容量和升级布局。

生成器不自动启动硬件、申请房间或下载依赖。语音模板内的准备脚本只导出固定提交的三个库，已具备本地源码时可传 `--repo /path/to/cubee-ai-cores3`。重新检出工程后需重新执行。接入已有工程时，将 `cubee_rtc` 放在项目 `components` 下或加入 `EXTRA_COMPONENT_DIRS`，让 IDF 在解析嵌套依赖前加载它的 `override_path`。仅从 `cubee_voice` 间接导入可能解析到不兼容的注册表版本。示例见 [CMakeLists.txt](../examples/livekit_voice/CMakeLists.txt)。

## 2. 出厂身份和网络前提

[身份组件](../components/cubee_identity/include/cubee_identity.h)可以单独使用，不依赖协议核心。启动时调用 `cubee_identity_load(expected_product, &identity)`，只读打开 `factory_nvs/factory_cfg`。要求产品标识完全一致。加载失败会清空输出并返回错误，不回退到另一套凭据，不自动擦区。不要打印结构体或原始 NVS 数据。

| 键 | 出厂类型 | 上限与使用条件 |
| --- | --- | --- |
| `product_key` | string | 100 字节，必需。选配 OTA 的产品还需满足 OTA 的 64 字节限制 |
| `mqtt_device_id` | string | 128 字节，必需，不允许空白、控制字符、`/`、`+`、`#` |
| `mqtt_secret` | string | 256 字节，必需，不接受空值或占位符 |
| `mqtt_host` | string | 253 字节，主机名或 IPv4，不含端口、路径和协议前缀 |
| `mqtt_port` | u32 | 1～65535，拒绝 1883，仅建立 TLS 连接 |
| `ntp_host` | string | 253 字节，仅使用产品指定的时间源 |

字段长度按 UTF-8 字节计，不包含结尾 NUL。身份组件允许缺少主机、端口和时间源，此时对应字段置零，已有产品可以使用自己明确配置的端点。新工程模板要求表中全部字段就绪，默认 STA 已有可用凭据。空白设备需先按产品流程完成出厂和 Wi-Fi 配置。选配配网时，按[配网说明](optional.md#wi-fi-配网)在联网前切换到受保护的限时热点，默认不会开放热点。

## 3. 注册命令

在生成工程 `main/main.c` 获取 `device` 后、启动 Wi-Fi 前登记产品路由。下例中的两个回调由产品提供，签名和校验示例见[普通命令示例](../examples/command/main/main.c)。

```c
const cubee_route_t route = {
    .type = "writeProperty",
    .validate = validate_property,
    .execute = apply_property,
};
if (cubee_device_register_command(device, &route) != CUBEE_OK) {
    // 此时还未启动客户端，关闭会话后才能清理身份。
    if (cubee_session_destroy(session) == CUBEE_OK) cubee_identity_clear(&identity);
    return;
}
```

未注册的命令会明确拒绝。校验只做有界检查，执行回调在任务中操作硬件。主任务示例适合耗时短的动作，长操作返回 `CUBEE_DEFERRED`，实际完成后调用 `cubee_device_complete`。成功终态第一次入队后才会调用 `after_done`，产品据此发送变化的属性。

## 4. 在已有工程中单独使用会话

[会话组件](../components/cubee_session/include/cubee_session.h)只依赖设备核心和 IDF，不要求工厂分区。产品可直接传入自己的身份和端点。将 [session.defaults](../profiles/session.defaults) 合入消费工程，保留 ESP-MQTT API 锁。常供电产品可再合入 [deskpet.defaults](../profiles/deskpet.defaults)，并在每次初始化 STA 后、启动前调用 `cubee_low_latency_apply_sta`。已有构建请检查实际 `sdkconfig`。

1. 创建 `cubee_session_t`，传入长期有效的身份、主机、端口、时钟和唤醒回调。通过 `cubee_session_device` 借用协议核心。一个设备只运行一个客户端。已有客户端保留时直接用 `cubee_device`。
2. 按真实顺序调用 `cubee_device_wifi`。在网络任务定期调用 `cubee_session_service`，按返回值处理 Wi-Fi 动作。仅获得 IP 且产品提供可信 Unix 毫秒时才建立连接。会话负责 TLS 证书链和主机名校验，使用相同的设备 ID 作为客户端标识与用户名。
3. 组件管理连接代次、双订阅、分片、普通回执和断线恢复。产品不要再调用 `begin`、`recover` 或自行驱动 MQTT。两个订阅确认齐备前可接单，业务执行等待就绪。唤醒后由单一任务执行 `cubee_device_poll`。不能把轮询推迟到下一次周期遥测。
4. `cubee_session_ready` 返回非零代次后，用该代次调用 `cubee_session_send`。仅允许本机的 `req`、`telemetry`、`event`、专项 `cmd/ack` 和 `log`。普通遥测允许 QoS 0，日志仅允许 QoS 0、零票据及最多 2048 字节，其余使用 QoS 1。日志使用低优先级任务直发，发件箱非空时返回 `CUBEE_FULL`。传入非零票据时必须提供 `published` 回调。票据在当前代次的主动发布中唯一，可在发送返回前收到确认。
5. 客户端关闭自动重连，保活 60 秒，发件箱 16 KiB。主动上报入队前检查剩余额度，预留约 4 KiB 给普通回执。普通回执 24 格、主动上报 8 格带票据记录。已有主动上报正在入队或额度不足时返回 `CUBEE_FULL`，请保留业务数据并稍后重试。回执入队不等待主动上报回调或 PUBACK，已进入 ESP-MQTT 队列的消息按其原有顺序发送。
6. 掉线或发件箱过期后，网络任务停掉旧客户端并确认销毁，再恢复普通命令未确认的回执。主动上行由发送方按业务身份补发，必须丢弃旧代次票据。切换产品或停机时先停止外部输入、排空业务，再由网络任务调用 `cubee_session_destroy`。返回 `CUBEE_FULL` 时保留实例继续服务和结算，成功后才能清理身份。

### 组合 OTA

`cubee_ota_config_t.session` 返回 `cubee_session_ready` 的代次。将 OTA 发布回调中的 `CUBEE_OTA_ACK`、`CUBEE_OTA_EVENT`、`CUBEE_OTA_VERSION` 分别映射到 `CUBEE_CHANNEL_ACK`、`CUBEE_CHANNEL_EVENT`、`CUBEE_CHANNEL_TELEMETRY`，用 QoS 1 和原代次发送。只在 `cubee_session_send` 返回 `CUBEE_OK` 时报告交接成功。若其他上行也需要票据，产品必须区分票据来源。只有对应的 OTA 票据才转交 `cubee_ota_puback`。按 [OTA 接入要求](optional.md#ota-适配)完成自检、签名、启动确认和升级互斥后，再启用专项路由。

## 5. 验收

主机运行 `bash tests/run.sh` 和 `bash tests/run.sh --sanitize`。检查 32 种生成组合、身份加载失败清空、双订阅、快速确认、并发上报、断线重放和销毁。构建后核对锁文件及分区表。实机另测首次联网、证书拒绝、授时失败、断线恢复，以及连续下发时接单、执行、终态和属性变化的分段延迟。50 ms 是 MQTT 单轮读等待配置。
