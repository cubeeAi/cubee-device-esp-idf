# 本地验证

在已激活 ESP-IDF 5.5.3 的 Linux / WSL 终端执行。主机测试使用 GCC 和 IDF 自带的 cJSON，不访问真实设备。示例构建互相隔离，不烧录。

## 主机回归

从 SDK 根目录运行。

```bash
bash tests/run.sh
bash tests/run.sh --sanitize
python tests/run_ota_tests.py --idf-path "$IDF_PATH" --optimize-size
CUBEE_SANITIZE=1 python tests/run_ota_tests.py --idf-path "$IDF_PATH"

# 使用本地历史提交导出旧版源码，双向验证原始记录。仅需已取回 v0.2.1 的 SDK 仓库。
mkdir -p build/compat-v021
git archive v0.2.1 components/cubee_ota components/cubee_version tests/ota | tar -x -C build/compat-v021
python tests/run_ota_tests.py --idf-path "$IDF_PATH" --optimize-size --compat-sdk build/compat-v021
```

## 示例构建

以下命令从 SDK 根目录开始。将 `examples/command` 替换为 `examples/optional` 或 `examples/product`，可构建选配组合或产品模板。

```bash
cd examples/command
for chip in esp32c3 esp32 esp32s3; do
    idf.py -B "build-$chip" -DIDF_TARGET="$chip" -DSDKCONFIG="build-$chip/sdkconfig" build
done
```

## 配网页面回归

浏览器回归使用两个隔离页面，模拟并发提交、冲突、刷新、丢失响应及重试。在提供 Node.js、Playwright 和 Chromium 的开发环境从仓库根目录执行 `node tests/provisioning.cjs`。默认使用 Playwright 自带浏览器，可通过 `CUBEE_CHROMIUM` 指定本地 Chromium 可执行文件。请求全部在内存中处理，无需设备或外部服务。

## 验证范围

主机回归覆盖 C 链接、完整分片与拒绝边界、并发重投、异步句柄、发件箱失败与丢失、缓存淘汰、旧会话隔离及恢复预算。芯片示例的编译和模拟回执不代表真实 MQTT 联调、产品镜像内存验收或实机时延测试通过。

OTA 回归使用 IDF Python 环境的 cryptography 生成一次性离线夹具，链接真实 mbedTLS 与 cJSON。模拟 HTTP、NVS、FreeRTOS、分区和启动选择。只写入 build 目录。签名私钥仅在测试进程内生成，产品公钥由产品配置传入。可选组件示例只验证链接、参数和路由接入方式，不自动开放热点、写入凭据或触发升级。

## 媒体组件验证

主机回归沿用上面的 ESP-IDF 5.5.3 环境，新增部分需要支持 C++20 日历的编译器。在 SDK 根目录运行。示例工程已指定 ESP32-S3。不同 IDF 版本构建同一示例时请分开工作树或使用干净的消费工程，避免复用其他版本的托管依赖和锁文件。

```bash
bash tests/run.sh
bash tests/run.sh --sanitize
idf.py -C examples/local_audio build
idf.py -C examples/media_session build

# 以下使用 ESP-IDF 6.1，在 SDK 根目录准备带补丁的三个媒体库。
python tools/prepare_livekit.py
idf.py -C examples/livekit_voice build
```

### 第一期记录

| 验证 | 结果 |
| --- | --- |
| 主机普通与 ASan、UBSan 两轮 | 均通过。覆盖原有测试、默认生成与依赖隔离、PCM 上限、音量静音、AEC/VAD 回调、重复响应、身份与过期拒绝、申请和连接超时、断网后重建、打断与首播、ACK 失败重投、重复结束、排空、关闭失败重试及 100 轮启停 |
| 基础 examples/product，IDF 5.5.3 | ESP32、ESP32-C3、ESP32-S3 均构建通过，应用分别为 0xed460、0xfe010、0xedf30 字节 |
| examples/local_audio，ESP32-S3 | IDF 5.5.3 与 6.1 均通过，应用分别为 0x37950、0x35a60 字节。锁文件仅含 IDF、board、audio、CoreS3 驱动与 esp_codec_dev |
| examples/livekit_voice，ESP32-S3 | IDF 6.1 构建通过，应用 0x24f850 字节，链接 CoreS3、LiveKit、AEC 和 VAD。未适配 IDF 5.5.3 |
| 生成独立产品 | IDF 6.1 的 `--with voice` 完成远端固定提交提取与构建。另验证 `--with voice camera media_session provisioning ota` 从本地 Git 提取并构建。生成模板只声明组件，未启动语音服务 |

主机测试用替身替换 MQTT 投递、房间和硬件，不能验证实际驱动、第三方线程或音质。实板待验。使用与示例分区表匹配的出厂身份、STA 配置、授时与平台授权。先确认本地录一秒再回放，再在语音示例中用触屏按键启动，观察 STREAMING、双向声音、首播、讲话打断和正常结束。检查 ACK 发出后才退房，再次触摸应创建新会话。另测断网恢复和关闭 AEC 前后的回声。每轮开始前与回到 IDLE 时记录 internal、psram 和 tasks，区分首次初始化与稳定轮次。

### 第二期记录

| 验证 | 结果 |
| --- | --- |
| 主机普通与 ASan、UBSan 两轮 | 均通过。组合申请冲突、超时回收、过期 ID、关闭失败隔离、分辨率和格式匹配、带帧停机拒绝、旧票据、畸形帧及 RTC 消费失败后的帧回收 |
| examples/media_session，ESP32-S3 | IDF 5.5.3 与 6.1 均构建通过，应用分别为 0x3e850 和 0x3b890 字节 |

实板待验。多业务示例连续 20 轮采集，每轮故意让第二路申请冲突并由消费者拒收帧。检查 returned 逐轮增长到 20，比较第 0、1、10、20 轮的内部可用堆、PSRAM 和任务数。当前未连接板卡，没有这些实测值或泄漏结论。当前 LiveKit 补丁版无视频轨，自动化只验证注入的 RTC 视频消费者接口。
