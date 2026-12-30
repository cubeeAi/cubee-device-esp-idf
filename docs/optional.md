# 选配组件接入

基础组件接入步骤以 ESP-IDF 5.5.3 为例，适用于 ESP32、ESP32-C3 和 ESP32-S3。按产品需求在 `main/idf_component.yml` 中声明组件，同一工程使用同一个 Git 标签或提交。新产品可直接[生成独立工程](product.md)。

| 组件 | 何时引入 | 依赖的其他 Cubee 组件 |
| --- | --- | --- |
| [cubee_log](../components/cubee_log/include/cubee_log.h) | [实时诊断日志](#实时诊断日志)，当前位于 `main` | 无，使用 IDF json、esp_partition、esp_hw_support |
| [cubee_identity](../components/cubee_identity/include/cubee_identity.h) | 从只读出厂分区验证身份和端点 | 无 |
| [cubee_session](../components/cubee_session/include/cubee_session.h) | 由 SDK 管理 TLS、双订阅、收发和重连 | cubee_device |
| [cubee_device](../components/cubee_device/include/cubee_device.h) | 普通命令与专有路由 | 无 |
| [cubee_version](../components/cubee_version/include/cubee_version.h) | 独立上报运行固件和启动信息 | 无 |
| [cubee_ota](../components/cubee_ota/include/cubee_ota.h) | 带验签和启动回滚的主固件升级 | cubee_version |
| [cubee_net_diag](../components/cubee_net_diag/include/cubee_net_diag.h) | 产品已定义 networkRecovered 事件 | 无，纯头文件 |
| [cubee_provisioning](../components/cubee_provisioning/include/cubee_provisioning.h) | 本地热点配网 | 无 |

ESP32-S3 的[媒体组件](#esp32-s3-媒体组件)按独立的版本和硬件要求选配。

例如已有自己的 MQTT 客户端，只想增加 OTA 和配网时使用以下清单。`cubee_ota` 通过同仓库相对路径解析版本依赖。用组件管理器 2.5.2 校验锁文件中的同一提交。只有版本上报需求时，把第一项的名称与路径末段换成 `cubee_version`，删除第二项即可。

```yaml
dependencies:
  cubee_ota:
    git: https://github.com/cubeeAi/cubee-device-esp-idf.git
    path: components/cubee_ota
    version: "v0.4.0"
  cubee_provisioning:
    git: https://github.com/cubeeAi/cubee-device-esp-idf.git
    path: components/cubee_provisioning
    version: "v0.4.0"
```

保留产品原来的分区、凭据与控制策略。固件接入和回退应一起变更 manifest、锁文件、构建配置与适配代码。避免把整个 SDK 的 `components` 加到自动发现路径，否则全量构建可能会触发未选功能的要求。

## 独立版本报告

启动任务调用一次 `cubee_version_init`，传入真实硬件型号、芯片型号及是否需要完整包摘要。将快照保留到重启，获得可信 UTC 后调用 `cubee_version_report`，返回值交给现有客户端按 QoS 1、非 retained 向 `telemetry` 发送。入队时复制，之后用 `cJSON_free` 释放。失败后保留快照，重新查询实际时间。也可以用 `cubee_version_append` 添加到已有 JSON 对象。

```c
// 使用产品的实际型号和时钟。此处假设调用方已在启动时初始化 snapshot。
char *body = cubee_version_report(&snapshot, utc_seconds);
if (body) {
    bool queued = enqueue_telemetry_qos1(body);
    cJSON_free(body);
    if (!queued) schedule_version_retry();
}
```

未要求摘要时跳过 Flash 扫描。要求摘要时校验实际镜像长度，按 4 KiB 读取完整运行包，失败会使初始化失败。当前支持标准 IDF 主应用 `MAIN/FIRMWARE`。启用 OTA 时使用 `cubee_ota_version()` 取得同一份快照，避免生成第二个 `bootId`。独立关键版本报告由 OTA 维护。普通遥测需要附带版本时先检查 `cubee_ota_version_report_ready()`。

## OTA 适配

1. **核实硬件。** 需要两个可用应用槽、`otadata` 和独立 NVS 分区 `ota_state`。开启 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` 与 `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y`。确认在役 bootloader 支持回滚和 TLS 信任链有效。[示例分区](../examples/optional/partitions.csv)只用于新建的 4 MiB 构建。桌宠的槽为 `0x1F0000`，小夜灯为 `0x1E0000`，两者状态分区均为 `0xE000`。鱼缸现有布局缺少该状态分区，先选版本组件即可。
2. **配置。** 硬件和身份就绪后、开放控制前调用 `cubee_ota_init`。传入产品预置的 P-256 SPKI 公钥 PEM、产品及设备标识、硬件型号、芯片与单槽上限。SDK 还核对实际非活动分区大小。密钥和产品配置不随 SDK 分发。此组件为本次启动的常驻单例，保留指针及回调上下文至重启。初始化失败禁止注册升级路由，不自动擦除异常存储。
3. **会话。** `session` 返回已就绪的唯一连接代次，离线返回 0。每次重建或重连更换代次。`utc_ms` 返回可信 Unix 毫秒，尚未校时返回 0。`publish` 必须核对代次，将 ACK、事件、版本分别映射到当前设备的 `cmd/ack`、`event`、`telemetry` Topic，只入队，不等网络。将非零票据与实际客户端、代次、MQTT packet ID 一起登记，按发送方区分普通核心与 OTA 票据。收到对应 `MQTT_EVENT_PUBLISHED` 后调用 `cubee_ota_puback(session, ticket)`，断线后清理失效映射。
4. **下行。** 按[示例](../examples/optional/main/main.c)为 `ota.switch` 注册唯一 `handoff`。`cubee_ota_submit` 只复制最多 8192 字节并尝试入两格队列。失败时调用方快速拒绝。旧记录的 `reqId` 上限为 127 字节，超长明确拒绝。临时扩展不进入任务记录。不要打印完整下行、下载链接和凭据。
5. **互斥。** `acquire` 必须原子检查产品配网、重启和普通动作并占用升级窗口，失败时保持产品原状态。可安全结束的安装失败走 `release`，成功激活后重启。持久化故障保持保护状态。重启恢复阶段普通控制也需检查 `cubee_ota_busy()`。`self_test` 在待确认镜像上执行本地硬件自检，返回失败则请求回滚。初始化不能依赖网络通畅。
6. **协议。** 支持 MANUAL、SILENT、FORCED、SCHEDULED 和 GRAY。平台负责确认、维护窗口、审批和批次，设备要求 FORCED 带有效 UTC 截止时间，拒绝未知模式。所有模式仅支持允许启动回滚和安装后重启的已签名单模块主固件升降级。先按 [AiBot OTA 合同](https://github.com/cubeeAi/AiBot/blob/85beefc867620729fae00503f97f2bbee32ac22f/doc/接入/OTA/OTA固件对接指南.md)校验并持久化，再发 `ACCEPTED`。收到对应 PUBACK 后，将同一 `reqId` 的 `DONE` 和首条 `DOWNLOADING 0%` 一起落盘。依次确认两条消息的 PUBACK 后才下载到非活动槽。`DONE` 只表示 `ota.switch` 已启动升级流程，安装失败或回滚仍通过 `otaProgress` 上报。HTTPS 不跟随重定向，核对完整包摘要、版本、长度及实际分区。重投按 `deviceTaskId + attempt` 与冻结计划核对，保留最近一次执行记录。重复进度重用原 `reportId`、序号和内容。先发送 `otaProgress` 终态，再报告实际版本，由平台判断业务结果。
下载中遇到 ESP-IDF 的 EAGAIN 会沿用原连接及摘要，连续 30 秒无数据则失败。下载中的 20% 和 40% 进度在 MQTT 断线后保留原信封，允许继续读取 HTTPS。进入校验前按原序补报。下载开始、校验、安装和重启前的确认中断时，在原任务预算及截止时间内等待重连并重发，不能跳过确认。进度送达失败报告 `PROGRESS_DELIVERY_FAILED`，不切换启动槽。

7. **资源与迁移。** 单个 OTA 工作任务栈配置为 12288 字节，持久化发件箱最多 4 条，每条 2048 字节，另有命令、签名、TLS 和下载缓冲。保留原 `ota_state/ota/execution` 格式 1 与原始签名合同，记录含临时下载 URL，应按产品策略保护 NVS。旧记录按结构体大小校验，不支持任意跨架构搬迁。迁移前在目标板验证旧记录读写、断电恢复、升级回退和可用内部堆。

桌宠继续使用[低延迟配置](../profiles/deskpet.defaults)。普通命令接单不等待 OTA 任务、UI 或 PUBACK。保留普通终态先于增量，发送方为回执留出容量。对比接入前后的首次控制、连续控制、刚发遥测、OTA 预检及重连后控制的分段 P50 / P95 与超时。50 ms 是读等待参数，不能用它代替端到端测量。

### 存储与内存

在 v0.2.1 和 v0.3.0 上用同一组主机测试条件比较，单次升级处理 100,000 字节模拟镜像、7 条进度与终态事件，包含新镜像启动确认及版本报告。提交量为交给 `nvs_set_blob` 的字节数，未测量物理擦写量和设备寿命。

| 项目 | v0.2.1 | v0.3.0 |
| --- | ---: | ---: |
| 单次成功升级的 NVS 提交次数 | 15 | 10 |
| 单次成功升级累计提交字节 | 300,480 | 200,320 |
| 记录相关常驻字节，三种目标的组合示例 ELF 符号 | 20,032 | 2,052 |
| 安装计划结构字节，主机 GCC | 6,856 | 2,632 |

- **内存预算。** 常驻量只统计完整记录或替代它的终态缓冲和指针。首次启动无记录时不申请完整记录。读取旧记录、预检后接单以及收到需核对旧任务的下发时，需有一块 20,032 字节的连续堆空间。还要为工作任务、原文、验签、TLS 和下载留出内存。资源不足时初始化失败或拒绝接单，保留旧记录。终态出队成功后释放该块，日常重连只读内存中的终态。
- **掉电边界。** 每条新进度先写入再发布。下载、校验和安装阶段收到 PUBACK 后，队列变空时把出队结果合并到下一次写入。在此之前掉电，可能再次发送已确认的进度，沿用原信封、`reportId` 和 `eventSeq`。重启后按实际槽位判断中断或回滚，不续刷。切换启动槽前的进度及其确认、恢复补报和终态仍单独提交。提交失败禁止激活镜像。
- **升级和回退。** 继续使用原来的 `ota_state/ota/execution`，不用清空状态分区。按[本地验证](testing.md#主机回归)分别编译两个版本，交换原始记录，覆盖接单后掉电、启动成功、启动回滚及再次切回后的终态重放。主机测试模拟 NVS、网络与分区。产品仍需上板核实实际分区、连续可用堆、断电恢复和回退。

### 并发与离线恢复

- OTA 工作任务在开始安装前、下载中、等待确认以及切换启动槽前检查已交接的请求。相同计划在排队时重放 `ACCEPTED`，进入下载后重放 `DONE`，首条进度尚未确认时允许幂等重发，另一任务返回 `BUSY`，同一执行身份但计划冲突会拒绝。切换启动槽前停止接收入队并限时确认末批回执。设备离线或传输失败时无法保证平台已收到回执。
- 启动后核实新镜像、通过本地自检并完成启动确认，或核实运行的确为上一任务的来源镜像后，允许恢复本地配网。此时 `cubee_ota_busy()` 可以为 false，而 `cubee_ota_version_report_ready()` 仍为 false。未恢复可信时间和会话时保留原记录。先补进度与终态，再发送真实版本。
- 版本报告通过非阻塞票据检查等待 PUBACK，未确认按 5 秒间隔重试。普通启动报告不阻塞新任务。上一任务的关键报告尚未完成时不覆盖任务记录。OTA 接单和切换前的进度仍须得到对应的传输确认。

## 网络诊断

将 `cubee_net_diag_t` 清零，在产品网络锁内更新。首次订阅全部就绪调用 `cubee_net_diag_ready`。错误线索传 `cubee_net_diag_error`，失联时调用 `cubee_net_diag_lost`，恢复订阅后再次调用 `ready`。使用单调毫秒计算离线时长。最早的失效信号决定原因，最多保留两条，满时 `ready` 返回 false，已有记录继续保留。

在产品任务中用 `cubee_net_diag_peek` 取得副本，首次取出时冻结可信 UTC 毫秒。在锁外使用固定的本次启动随机数调用 `cubee_net_diag_json`，把 `networkRecovered` 按 QoS 1 入队。成功后在锁内调用 `cubee_net_diag_sent` 确认相同序号。失败不移除，间隔至少两秒再试。该模块不持有 MQTT 客户端，也不创建任务。

## Wi-Fi 配网

沿用桌宠的手机列表、信号强度、密码显隐和手动输入，加入鱼缸的异步状态查询。单页资源离线嵌入，扫描列表最多 24 条，同名同安全级别去重，试连失败可修改后重试。

1. 产品显式开放有限时长的配网窗口，暂停自动重连、普通联网和 OTA。启动默认 AP 与 STA 网卡，使用 `WIFI_STORAGE_RAM` 和 APSTA 模式、受密码保护的设备热点。允许已有 WPA/WPA2 混合模式，推荐 WPA2 或 WPA3。热点密码由产品提供，SDK 不写入固定密码。
2. 调用 `cubee_provisioning_start`，传入原子保存回调 `save`。服务独占 80 端口，仅允许访问热点本机地址。手机连接设备热点后在浏览器打开热点的 IPv4 地址，页面通过 `GET /scan`、`POST /save` 和 `GET /wifi/status` 交互。扫描与保存需同源意图头，凭据只放 POST 正文。本地服务使用 HTTP，安全依赖受保护的热点与有限开放窗口。
3. 默认在独立任务中限时试连，切换 STA 前后保留热点。必须得到本轮 IP 并核对关联结果，才调用 `save`。该回调只持久化产品自己的凭据格式，失败要保留旧值。若产品已有网络状态机，传入限时 `trial` 回调替代内置试连，确保返回前清理旧事件。回调不能保留密码指针、直接停服或重启。
4. 产品任务读取 `cubee_provisioning_state`，保存成功后给页面留出查询时间，再调用 `cubee_provisioning_stop`。试连工作未结束时稍后重试。服务停止后产品关闭热点、重建连接或安排重启。桌宠重建 Wi-Fi 后重新应用低延迟 STA 策略。

### 自定义配网页面的试连编号

内置页面已处理以下规则。自定义 HTTP 客户端升级到 v0.2.1 时也要同步调整。

- 保留 `X-Cubee-Provision: 1`。每次明确提交时生成 16 个随机字节，以 32 个小写十六进制字符作为 `X-Cubee-Trial` 发给 `POST /save`。缺失或非法编号返回 HTTP 400。编号只用于识别结果，不替代受保护的热点或鉴权。
- 本次 `GET /wifi/status` 查询应使用相同的 `X-Cubee-Trial`。页面只将编号放入 `sessionStorage` 以支持刷新，不保存密码。POST 响应丢失时查询原编号，不自动重发凭据。用户主动重试时换新编号。
- 只有本次对应的 `saved` 表示保存成功。设备正在处理其他页面或已经由其他页面完成时，查询分别返回 `other_busy` 或 `other_saved`。收到 HTTP 409 表示本次未受理，不能把其他手机的结果显示为本次成功。

## 实时诊断日志

当前源码提供[内存队列](../components/cubee_log/include/cubee_log.h)和[离线存储](../components/cubee_log/include/cubee_log_store.h)，每台设备各使用一个实例。组件不安装串口钩子、不创建任务、不自动修改分区表。

1. **准备分区。** 在产品分区表单独划出 `diag_log,data,0x40`。传给 `cubee_log_store_open` 的字节预算不得挤占应用、身份或 OTA 状态。有效容量取预算和实际大小的较小值，向下取整至擦除块。至少 4 块，其中两块轮换保存元数据、一块用于安全轮换，剩余块存行。小夜灯配置 64 KiB，按 4 KiB 块计有 13 块可同时保留数据，实际条数取决于行长、块头与重启次数。
2. **恢复和控制。** 取得设备身份后、联网前打开存储并调用 `cubee_log_restore`，每次启动先生成一次与版本遥测共用的 `bootId`。开关默认关闭。完成命令鉴权、分包、去重后调用 `cubee_log_parse`，只允许 `enabled` 和 `categories`。接单后在任务内调用 `cubee_log_apply`，传原 `reqId`。成功切换才重新 `restore`，重复请求不重置队列。持久化失败必须回失败。开关执行后及重连时用 `cubee_log_report` 添加顶层遥测。不依赖 UTC 校时或计时关闭。
3. **采集。** 即使网络断开也将安全模板传给 `cubee_log_write`。同时传入启动后毫秒数和可信 Unix 秒。未校时时后者填 0，补发时只标注原启动后毫秒数。禁用原始用户数据、凭据、网络报文和音视频。RAM 最多 14 条，满时优先保留高等级记录。断开及离线写入后调用 `cubee_log_offline`，在后台任务逐行归档。调用 `cubee_log_pin_offline` 固定队首后，在内存锁外将队首、当前启动标识和累计丢弃数交给 `cubee_log_archive`，非负返回值累加到 `dropped`。用 `cubee_log_finish` 只消费提交成功的行。
4. **实时发送。** 连接就绪且控制、告警、OTA 空闲后，使用 `cubee_log_peek` 和 2049 字节输出缓冲。发送后按结果调用 `cubee_log_finish`。单包最多 2048 字节、8 行，每行最多 512 字节。没有更多数据时等待 500 毫秒组包。发送到 `cubee/{deviceId}/log`，QoS 0、非保留。采用 SDK 会话时使用 `CUBEE_CHANNEL_LOG`，在低优先级任务执行。
5. **恢复补发。** 使用 `cubee_log_replay` 读取原启动记录，只在同一连接与会话本地发送成功后调用 `cubee_log_advance`。-1 保留游标退避，-2 调用 `cubee_log_skip_corrupt` 跳过坏块剩余部分并计损。重启可能重发未结算块。补发单独错峰并共享 `next_send_ms` 额度，按包长维持总计 4 KiB/s，单包突发最多 2 KiB。QoS 0 不确认服务端收件。
6. **同步。** 使用单一存储任务或存储锁串行访问分区，保持 RAM 锁短小。归档期间不得更换配置或移动固定行，网络调用不得持锁。旧发送任务返回后先核验连接、会话代次，禁止推进新队列。关闭或切换身份后旧块立即逻辑失效，物理空间在轮转时回收。

## ESP32-S3 媒体组件

以下组件均可通过[生成器](product.md#生成媒体工程)选配。板型示例使用 [M5Stack CoreS3](https://docs.m5stack.com/en/core/CoreS3) 的 16 MB Flash、8 MB Quad PSRAM、ES7210、AW88298、FT6336U 与 GC0308。请核对板型，缺少摄像头的变体不能直接运行预览示例。

### 板级与音频

1. 在产品层实现 [cubee_board.h](../components/cubee_board/include/cubee_board.h) 的驱动表，并让表、模式列表和上下文存活至停机。无对应能力的接口置空。查询 `cubee_board_capabilities` 不会启动外设。参考[总线与供电](../examples/common/cores3_bus.c)和[CoreS3 音频](../examples/common/cubee_cores3/cores3.c)。同一物理总线仅初始化一次。GPIO0 是 MCLK，示例使用触摸上升沿。
2. 清零 [cubee_audio_t](../components/cubee_audio/include/cubee_audio.h)，按需用 `CUBEE_MIC`、`CUBEE_SPEAKER` 或两者启动。业务任务调用 capture、queue 和 play。每次传递 16 kHz 单声道有符号 16 位 PCM，320 点即 20 ms。软件音量为 0～100，静音只影响扬声器。写入失败保留队首。清空只丢弃未交付的缓冲，退出时调用 stop。
3. 可选 DSP 在采集后先做 AEC，再做 VAD。CoreS3 将 MIC1 与 MIC3 硬件回采同步解交织。语音示例的 [ESP-SR 适配](../examples/livekit_voice/main/processing.c)在 `menuconfig → CoreS3 voice` 独立开关两项能力，每轮释放算法状态。AEC 额外延迟一个算法块，需实测回采时延和音量。普通录放不会引入 LiveKit、摄像头 SDK 或唤醒模型。

### RTC 和语音生命周期

- [cubee_rtc](../components/cubee_rtc/include/cubee_rtc.h) 通过 `cubee_livekit()` 选择后端。按 join、poll、发布与订阅 PCM、收发可靠数据、leave 使用。应用持有硬件，媒体线程只操作有界队列。房间及其回调上下文按轮创建，关闭成功后再释放队列。发布成功表示本地接受。
- [cubee_voice](../components/cubee_voice/include/cubee_voice.h) 复用已有 `cubee_session_t`。创建时传入同一设备 ID、可信 Unix 毫秒时钟、板级表和后端。将 MQTT `on_response` 转给 `cubee_voice_response`。其他 API 在同一个业务任务执行，事件回调只通知产品，不重入。停止转发后再销毁。
- 产品完成授权和交互后调用 start。向现有 req 通道发送 QoS 1 的 `startVoiceSession`，请求时间用 Unix 秒。只接受本次 reqId、当前 MQTT 代次、确认态权限、匹配的房间和设备身份、可用的交互能力及未过期的短期凭证。令牌仅驻留内存，禁止打印报文或写入 NVS。不要在客户端保存 LiveKit API Secret。
- 用单调毫秒驱动 poll。申请最多 10 秒，连接最多 30 秒，凭证剩余不足或等于 5 秒时退出。连接成功后才开麦。半双工播放期间上行送静音。每轮 poll 最多处理四条控制消息、一次采集和一次播放。首播事件表示该次输出的首帧已被播放驱动接收，不代表已测得声学出声。VAD 只通知语音开始。
- 数据通道沿用 `cubee.voice.control.v1`。检查发送者身份、角色、版本、设备、会话和序号。匹配当前 `output.intent` 的 `output.ended/interrupted` 才清空旧播放。结束请求按发送者和 reqId 缓存八条结果、保留 60 秒。对端重投可重发同一 ACK，发送失败不会执行退出。
- `session.end` 的 `immediate` 需要 inputMessageId。只有匹配已完成输出段的 `drain` 才接受，否则回 `DRAIN_UNAVAILABLE`。ACK 交给可靠通道后停止采集，至少保留 100 ms 发送窗口。排空检查解码队列和 PCM，并留出距上次提交 200 ms 的尾帧窗口，最多 3 秒。没有硬件 DMA 排空确认，也没有对端二次确认。
- 手动取消、断线、凭证过期或失败时先撤销请求，再退房、停止媒体回调、释放编解码器和板级通道。清理失败停在 CLOSING，须重试 stop。网络恢复后重新触发 start，生成新请求，不复用旧令牌。

### 多业务与摄像头

[资源仲裁](../components/cubee_media_session/include/cubee_media_session.h)和 MQTT 会话各自独立。一个板级管理器由一个任务串行驱动。唤醒占麦克风，提示音占扬声器，AI 或对讲组合申请两者，预览占摄像头。先用 `cubee_media_acquire` 一次性申请所有位，再打开外设。异步事件带原租约 ID，处理前用 `cubee_media_current` 过滤旧回调。产品按最短租约安排 poll，启动失败或正常退出立即 release。清理回调必须幂等，失败时资源保持占用，使用原 ID 重试释放。

[摄像头](../components/cubee_camera/include/cubee_camera.h)通过 modes 查询格式和分辨率，按 start、take、give、stop 使用。只允许借出一帧，持帧时拒绝停止，票据跨启停递增。可用 `cubee_camera_forward(&camera, cubee_rtc_video, &rtc)` 同步交给具备视频轨的驱动，投递失败也归还。固定的 CoreS3 LiveKit 版本仅有音频轨与数据通道，视频返回 `CUBEE_MEDIA_UNSUPPORTED`。传感器驱动只在预览示例显式接入。RTC 的第三方 esp_capture 会传递引入摄像头和 ESP-SR 包，示例未启用唤醒词。

### 容量与验证边界

| 项目 | 配置或静态数据量 |
| --- | --- |
| PCM | 每帧 640 字节，播放队列 6 帧，满时返回 BUSY |
| LiveKit | 上行 4 帧，下行 6 帧，满时丢当前帧。控制队列 4 包，单包正文最多 1024 字节 |
| 解码与控制 | 压缩音频 FIFO 8192 字节，驻留上限 200 ms。去重缓存另含请求原文和应答 |
| 本地录放 | 一秒录音数组 32000 字节 |
| 摄像头 | QVGA RGB565 单帧 153600 字节，使用一块 PSRAM 帧缓冲 |

以上不含任务栈、TLS、DMA、算法、驱动和分配器开销。实际余量与泄漏检查见[验证记录](testing.md#媒体组件验证)，第三方来源见[许可说明](../THIRD_PARTY_NOTICES.md)。
