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
