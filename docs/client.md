# 接入已有 MQTT 客户端

保留应用的 MQTT 客户端时，按 [README](../README.md#接入已有-esp-idf-工程)引入 `cubee_device`。它通过 C 接口处理 Cubee 命令、回执和恢复决策，网络、MQTT 客户端和业务任务由应用管理。每个实例对应一个设备身份和一条 MQTT 会话。由 SDK 管理客户端的应用参阅[会话接入步骤](product.md#4-在已有工程中单独使用会话)。

## 连接与事件适配

完整类型和返回值见 [cubee_device.h](../components/cubee_device/include/cubee_device.h)。生产环境必须使用已校验的设备身份和 TLS 证书链、主机名验证。`clientId` 和 `username` 都取本机 `deviceId`。回调上下文由产品持有，存活至实例销毁。组件不会触碰分区或创建后台任务。

| 时机 | 产品调用与约束 |
| --- | --- |
| 启动 | `cubee_device_create` 复制设备标识；连接前用 `cubee_device_register_command` 登记普通路由或专项接管路由。普通路由必须同时提供快速校验和执行函数 |
| Wi-Fi 事件 | 将启动、关联、获 IP、失 IP、断开和停止按实际顺序传给 `cubee_device_wifi`。初始网络准备完成后再调用 `cubee_device_begin`，记录返回的非零 session |
| MQTT 连接 | 产品通过唯一客户端以 QoS 1 分别订阅 `cubee/{deviceId}/cmd` 和 `cubee/{deviceId}/resp`，将两次订阅的 ID 交给 `cubee_device_connected`。每条 SUBACK 检查只有一个授权字节后传给 `cubee_device_suback`，非法格式传 -1 |
| MQTT 数据 | 按原顺序把 Topic、数据、长度、`current_data_offset` 和 `total_data_len` 交给 `cubee_device_receive`。同实例只用一个接收线程，禁止重入。首片必须带完整 Topic，续片允许省略 |
| 回执入队 | `enqueue` 验证仍是对应客户端和 session，以 QoS 1、非 retained 交给 outbox，成功才返回 true。SDK 只在回调期间借出 JSON。失败时立即返回，不等待网络 |
| 传输确认 | 为非零 ticket 保存客户端、会话和 packet ID 到票据的有界映射。使用同步保护，避免快速确认先于登记。`MQTT_EVENT_PUBLISHED` 仅对已匹配的消息调用 `cubee_device_puback`，确认后释放映射。重复回执和拒绝可能使用零票据，无需跟踪 |
| 业务执行 | `wake` 只通知工作线程。双订阅就绪后由单一 worker 调用 `cubee_device_poll`，一次最多处理一条。按产品每轮预算处理，若仍有待办再调度，不能让接单等到遥测定时器 |
| 掉线和恢复 | 传入原连接 session 调用 `cubee_device_disconnected`。在现有网络任务定期调用 `cubee_device_recover`，输入单调毫秒、随机数和当前禁止无线重启的标志。按返回动作驱动系统，重连使用新 session。禁用 MQTT 客户端自动重连，避免两个恢复流程同时运行 |
| 停机 | 停止新输入，等待工作线程结算及可靠消息确认，解绑回调后再 `cubee_device_destroy`。返回 `CUBEE_FULL` 时实例仍有效，须先排空在途操作。普通命令记录不跨重启 |

适配器需要隔离迟到的驱动事件，事件关联的 session 在发起操作时确定，不能回调时读取最新值冒充旧事件。无线驱动重建后重新投递真实启动和关联事件。`CONNECT_WIFI` 调用失败输入 `WIFI_DOWN`，MQTT 同步启动失败与断开一样处理。失去 IP 的旧客户端要按 `DISCONNECT_MQTT` 要求关闭。单次调用只返回一个动作。

`on_response` 负责按现有产品请求表核对 `type`、`reqId` 和有效期。专项 `handoff` 适用于已有持久接单逻辑的 OTA、养成等命令，转交后由产品独占拒绝、接单、执行与重放。两者只做快速校验和复制，可在第二条 SUBACK 前到达，实际业务须等待就绪。不得将 `extensions`、原始敏感载荷或凭据写入日志和持久化回执。

## 回执顺序和失败恢复

1. 新命令校验通过后预留槽位，接收线程立即尝试将 `ACCEPTED` 入队。入队失败返回 `CUBEE_SEND_FAILED`，释放预留并恢复原缓存，不执行动作。成功后即可由 worker 执行，不必等 PUBACK。
2. 执行函数返回 `CUBEE_DONE` 或失败码。异步业务返回 `CUBEE_DEFERRED`，保存本实例的 handle 并在动作结算后调用一次 `cubee_device_complete`。回调里的指针都不能留给异步任务；产品需给异步操作设置超时和安全取消路径。
3. 完成时冻结终态，优先提交 `DONE` 或失败回执。终态交接失败返回 `CUBEE_SEND_FAILED`，结果仍保留。发送额度恢复后再次 `poll`，不得重做动作或再次 complete。`after_done` 只在成功终态首次入队后通知一次，产品据实际变化发送增量。
4. 普通断线保留缓存，ESP-MQTT 负责已有 outbox 的重传。只有原客户端发件箱已确定销毁时才调用 `cubee_device_outbox_lost`，同时清理旧票据映射。恢复后 `poll` 按原业务身份、时间与序号先补未确认的接单，再补终态。传输确认不能代替执行结果。
5. 专项接管路由先按 type 分流，避免同名回执跨路由重放。普通命令去重键为本机 `reqId`。预留或发送中的重投返回 `CUBEE_AGAIN`，不抢先宣告接单。已有结果的重投保持同一回执。收到 `CUBEE_FULL` 或传输失败不能忙等，留待容量恢复。记录淘汰或重启后不保证去重。

| 限制 | v0.4.0 行为 |
| --- | --- |
| 命令路由 | 最多 16 个，type 最多 64 字节，重复注册失败 |
| 接收 | 单条 8192 字节，Topic 最多 256 字节，只接受本机两条精确路径；断线和坏片重置半包 |
| JSON | 最深 16 层，最多 128 个数字，容器和逗号合计最多 256 个。拒绝重复键、非法编码、NUL、尾随内容和非有限数。需要精确长整数的业务读取原始 wire |
| 在途与缓存 | 4 个在途，12 个去重槽，reqId 最多 128 字节。只淘汰已获终态传输确认的最早记录。适配器应能追踪每个槽的接单与终态，并在发件箱丢失时撤销旧映射 |
| 恢复 | 沿用桌宠的随机退避上限 30 秒、稳定 120 秒重置、双订阅 30 秒超时，保留关联后的 DHCP 窗口与 10 分钟内最多 3 次无线恢复预算。此处描述现有策略，新产品的完整会话策略另行验证 |

## 常供电设备的低延迟配置

常供电设备在应用的 `sdkconfig.defaults` 合入以下三项，已有构建还需核对最终生效的 `sdkconfig`。产品组件声明 `PRIV_REQUIRES mqtt esp_wifi`，按需包含 [cubee_low_latency.h](../components/cubee_device/include/cubee_low_latency.h)。

```ini
CONFIG_CUBEE_DEVICE_LOW_LATENCY=y
CONFIG_MQTT_USE_CUSTOM_CONFIG=y
CONFIG_MQTT_POLL_READ_TIMEOUT_MS=50
```

- 在创建 MQTT 客户端前对已配置身份与 TLS 的参数调用 `cubee_low_latency_configure`。该选项保留 60 秒保活、16 KiB 发件箱和单一重连调度。
- 常供电产品在初始化 STA 后、启动前调用 `cubee_low_latency_apply_sta`。驱动重建后重新应用，检查错误。它选择 `WIFI_PS_NONE`，可能提高耗电。协议核心不会自行修改省电设置。
- 在 `enqueue` 中使用 `cubee_low_latency_enqueue_ack`，正返回值为 packet ID。普通遥测限流，给关键回执留出容量。已入 ESP-MQTT 发送队列的报文不能靠调整 SDK 优先级插队。
- [ESP-MQTT 发送循环](https://github.com/espressif/esp-mqtt/blob/6af4446a48ea7fa54948edc4e62277ed70abb6e1/mqtt_client.c#L1737-L1824)会在每轮发送后等待可读事件。50 ms 是单轮读等待配置。真实命令还需测量排队、硬件执行、网络和平台耗时。

接入前后使用同一块开发板、同一网络和同一组产品指令测量端到端延迟。覆盖空闲首条、刚发 QoS 0 遥测、连发和重连首条。按 reqId 对照接单、领取、完成、PUBACK 和实际属性变化，分别记录 P50、P95、最大值、失败与重复执行次数。
