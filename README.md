# Cubee ESP32 设备接入 SDK

当前源码支持 ESP-IDF 5.5.3，协议、会话、身份、配网、版本、OTA 与日志组件同时适配 ESP-IDF 6.1.0。可按需引入 8 个组件。公开接口使用 C，内部复用桌宠的 C++ 恢复策略，支持 ESP32-C3、ESP32 和 ESP32-S3。一个实例处理一个设备身份和一条 MQTT 会话。

**新产品**可使用[工程生成器和接入指南](docs/product.md)。下例创建独立的 4 MiB 新板工程，包含只读身份、MQTT 会话和普通命令。常供电设备使用 `--deskpet`，电池设备可省略。构建前按产品核对分区和出厂配置。

```bash
python tools/new_product.py ../my_device --deskpet
cd ../my_device
idf.py set-target esp32c3
idf.py build
```

**已有 MQTT 客户端**可按下文继续单独接入 `cubee_device`。产品保留网络和传输所有权，核心处理双订阅、分片、命令分派、去重、回执和恢复决策。普通示例只注入本地事件。新产品模板仅在产品标识、出厂字段和网络条件满足时连接指定服务。

[可选组件接入指南](docs/optional.md)列出了依赖关系。会话依赖核心，OTA 依赖版本，其余均可独立使用。不会自动开启热点或升级。

| 需要的能力 | 组件 | 入口 |
| --- | --- | --- |
| 出厂身份与端点 | `cubee_identity` | [只读 NVS API](components/cubee_identity/include/cubee_identity.h) |
| TLS、订阅、收发与回执关联 | `cubee_session` | [会话 API](components/cubee_session/include/cubee_session.h) · [产品模板](examples/product/main/main.c) |
| 普通控制和恢复 | `cubee_device` | [核心示例](examples/command/main/main.c) |
| 版本与镜像事实 | `cubee_version` | [版本 API](components/cubee_version/include/cubee_version.h) |
| 签名升级、进度与回滚 | `cubee_ota` | [专项路由与互斥](examples/optional/main/main.c) |
| 实时诊断日志（源码新增） | `cubee_log` | [采集与组包 API](components/cubee_log/include/cubee_log.h) · [接入说明](docs/optional.md#实时诊断日志) |
| 掉线原因与恢复事件 | `cubee_net_diag` | [网络诊断 API](components/cubee_net_diag/include/cubee_net_diag.h) |
| 热点配网、试连和保存 | `cubee_provisioning` | [配网 API](components/cubee_provisioning/include/cubee_provisioning.h) · [离线页面](components/cubee_provisioning/cubee_setup.html) |

### 使用 main 上的新接口

使用包含以下接口的同一 SDK 提交并重新编译相关组件。已有 v0.4.0 标签保持原样。5.5.3 继续使用 IDF 自带的 JSON、MQTT 和 mbedTLS 3。6.1.0 通过组件管理器解析 cJSON、MQTT 依赖，版本和 OTA 组件使用 PSA 接口。请保留原有 OTA 分区、签名算法和设备身份。

- `cubee_session_create` 保留原有订阅和重连行为。需要更严格的会话策略时，使用 `cubee_session_create_with_policy`。策略全零与旧入口一致。`drop_retained` 丢弃保留的命令和响应，`require_qos1` 要求两次订阅都获准 QoS 1。
- `report_rejection` 使 `cubee_session_service` 在永久拒绝并回收客户端后返回一次 `CUBEE_REJECTED`。调用方决定是否暂停服务和何时恢复。服务器暂不可用仍走退避。
- `cubee_device_register_command` 维持按请求编号去重。普通命令可用 `cubee_device_register_command_with_intent` 额外比较语义键。键应仅反映目标操作，避免使用重发时间。每次接收计算一次，校验和执行回调可从 `cubee_message_t.intent` 读取同一个键。未注册时该字段为零。更新头文件后需重新编译调用方。仅在路由启用该检查时，复用同一请求编号改变操作会返回 `BAD_PAYLOAD`。
- 消息回调通过 `cubee_message_t.root` 借用完整 JSON。只在回调内读取，异步任务复制所需字段。异步动作可以 `CUBEE_CANCELLED` 完成。用 `cubee_device_pending` 查询未完成动作或未确认的普通回执，升级前仍需由产品阻止新的操作进入。

### 从 v0.3.0 升级

现有产品可只升级已选组件到同一 `v0.4.0`。原协议、OTA 存储格式、桌宠低延迟配置和已有接口保留。需要接管客户端时，先移除原 MQTT 生命周期和重连任务，再按[会话接入步骤](docs/product.md#4-在已有工程中单独使用会话)配置。无需更换量产分区或强行迁移旧身份。

### 从 v0.2.1 升级

v0.3.0 优化了可选的 `cubee_ota`，已有的公开接口、分区表和格式 1 记录保持兼容。只接入普通控制的产品无需增加 OTA 依赖，桌宠的低延迟配置保持不变。

- 任务结算后释放完整记录，重连时使用已冻结的终态。**恢复或接单时需能分配 20,032 字节连续堆内存**。请在产品实际网络、显示和业务负载下检查可用最大连续块。
- 中间进度的出队确认随下一份快照写入。此间掉电会按原身份补发最近一条进度，接单和切换启动槽前仍有独立的持久化检查。详细数据和验证范围见[存储与内存](docs/optional.md#存储与内存)。

### 从 v0.2.0 升级

- 普通命令在重放接单时收到异步完成通知，释放发送权后会再次唤醒业务任务。继续使用原有 `wake` 和 `poll`，不要重复执行硬件动作。桌宠低延迟参数保持不变。
- OTA 将本地镜像确认与联网补报分开。连续下发时复用相同任务的接单结果，其他任务返回 `BUSY`。普通启动版本的 PUBACK 不阻塞首次升级，未结算的升级仍按终态、版本顺序确认。保留原分区和格式 1 的记录。
- 内置配网页面自动关联每次试连。**自定义页面需同步更新**，`POST /save` 必须携带 `X-Cubee-Trial`，查询时沿用该编号。[请求约定和冲突处理](docs/optional.md#wi-fi-配网)见接入指南。

## 1. 添加依赖

在消费工程的 `main/idf_component.yml` 固定 Git 版本。构建环境需要仓库只读权限。用环境已有的 Git 凭据管理器授权，不在 URL、源码或日志中放入访问令牌。

```yaml
dependencies:
  cubee_device:
    git: https://github.com/cubeeAi/cubee-device-esp-idf.git
    path: components/cubee_device
    version: "v0.4.0"
```

执行 `idf.py reconfigure`，核对组件解析版本和来源，并按消费项目规则保存求解器生成的 `dependencies.lock`。[Git 依赖语法](https://docs.espressif.com/projects/idf-component-manager/en/latest/reference/manifest_file.html#git-dependencies)支持固定 tag。仓库内的[纯 C 示例](examples/command/main/main.c)通过相对路径加载同一组件，适用于尚未发布的本地开发。

## 2. 接入已有客户端

完整类型和返回值见 [cubee_device.h](components/cubee_device/include/cubee_device.h)。生产环境必须使用已校验的设备身份和 TLS 证书链、主机名验证。`clientId` 和 `username` 都取本机 `deviceId`。回调上下文由产品持有，存活至实例销毁。组件不会触碰分区或创建后台任务。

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

## 3. 回执顺序和失败恢复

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

## 4. 保持桌宠命令响应速度

常供电设备在应用的 `sdkconfig.defaults` 合入以下三项，已有构建还需核对最终生效的 `sdkconfig`。产品组件声明 `PRIV_REQUIRES mqtt esp_wifi`，按需包含 [cubee_low_latency.h](components/cubee_device/include/cubee_low_latency.h)。

```ini
CONFIG_CUBEE_DEVICE_LOW_LATENCY=y
CONFIG_MQTT_USE_CUSTOM_CONFIG=y
CONFIG_MQTT_POLL_READ_TIMEOUT_MS=50
```

- 在创建 MQTT 客户端前对已配置身份与 TLS 的参数调用 `cubee_low_latency_configure`。该选项保留 60 秒保活、16 KiB 发件箱和单一重连调度。
- 常供电产品在初始化 STA 后、启动前调用 `cubee_low_latency_apply_sta`。驱动重建后重新应用，检查错误。它选择 `WIFI_PS_NONE`，可能提高耗电。协议核心不会自行修改省电设置。
- 在 `enqueue` 中使用 `cubee_low_latency_enqueue_ack`，正返回值为 packet ID。普通遥测限流，给关键回执留出容量。已入 ESP-MQTT 发送队列的报文不能靠调整 SDK 优先级插队。
- [ESP-MQTT 发送循环](https://github.com/espressif/esp-mqtt/blob/6af4446a48ea7fa54948edc4e62277ed70abb6e1/mqtt_client.c#L1737-L1824)会在每轮发送后等待可读事件。50 ms 是单轮读等待配置。真实命令还需测量排队、硬件执行、网络和平台耗时。

产品切换前，用同一块桌宠、同一网络和同一组亮度与页面指令比较 `deskpetv1@4d4ee5e` 与接入版本。覆盖空闲首条、刚发 QoS 0 遥测、连发和重连首条。按 reqId 对照接单、领取、完成、PUBACK 和实际属性变化，分别记录 P50、P95、最大值、失败与重复执行次数。

## 5. 本地验证

在已激活 ESP-IDF 5.5.3 的 Linux / WSL 终端执行。主机测试使用 GCC 和 IDF 自带的 cJSON，不访问真实设备。示例构建互相隔离，不烧录。

```bash
tests/run.sh
tests/run.sh --sanitize
python tests/run_ota_tests.py --idf-path "$IDF_PATH" --optimize-size
CUBEE_SANITIZE=1 python tests/run_ota_tests.py --idf-path "$IDF_PATH"

# 使用本地历史提交导出旧版源码，双向验证原始记录。仅需已取回 v0.2.1 的 SDK 仓库。
mkdir -p build/compat-v021
git archive v0.2.1 components/cubee_ota components/cubee_version tests/ota | tar -x -C build/compat-v021
python tests/run_ota_tests.py --idf-path "$IDF_PATH" --optimize-size --compat-sdk build/compat-v021

# 也可切换到 examples/optional 或 examples/product，分别构建选配组合和新产品模板。
cd examples/command
for chip in esp32c3 esp32 esp32s3; do
    idf.py -B "build-$chip" -DIDF_TARGET="$chip" -DSDKCONFIG="build-$chip/sdkconfig" build
done
```

浏览器回归使用两个隔离页面，模拟并发提交、冲突、刷新、丢失响应及重试。在提供 Node.js、Playwright 和 Chromium 的开发环境从仓库根目录执行 `node tests/provisioning.cjs`。默认使用 Playwright 自带浏览器，可通过 `CUBEE_CHROMIUM` 指定本地 Chromium 可执行文件。请求全部在内存中处理，无需设备或外部服务。

主机回归覆盖 C 链接、完整分片与拒绝边界、并发重投、异步句柄、发件箱失败与丢失、缓存淘汰、旧会话隔离及恢复预算。芯片示例的编译和模拟回执不代表真实 MQTT 联调、产品镜像内存验收或实机时延测试通过。

OTA 回归使用 IDF Python 环境的 cryptography 生成一次性离线夹具，链接真实 mbedTLS 与 cJSON。模拟 HTTP、NVS、FreeRTOS、分区和启动选择。只写入 build 目录。签名私钥仅在测试进程内生成，产品公钥由产品配置传入。可选组件示例只验证链接、参数和路由接入方式，不自动开放热点、写入凭据或触发升级。

代码来源和许可见 [第三方声明](THIRD_PARTY_NOTICES.md)。
