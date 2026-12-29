#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ota_test_platform.h"

#include "cubee_ota_key.h"
// 只对 OTA 工作任务的指定大小注入分配失败，保留 cJSON 和验签的真实分配行为。
static size_t fail_allocation;
static void *test_malloc(size_t bytes) { return bytes == fail_allocation ? NULL : malloc(bytes); }
#define malloc test_malloc
#include "../../components/cubee_ota/src/cubee_ota.c"
#undef malloc

/** @brief 模拟有限 FreeRTOS 发布确认队列，不使用真实网络决定测试结果。 */
struct ota_test_queue { unsigned count; unsigned capacity, size; unsigned char items[]; };
/** @brief HTTP 替身只跟踪已读取字节，返回可重复计算摘要的测试固件。 */
struct ota_test_http { unsigned offset; };
static ota_record_t stored_record;
static unsigned record_reads, fail_commit_at;
static size_t stored_bytes;
static bool record_exists, commit_failure, connected = true, corrupt_body;
static unsigned commits, publish_count, write_count, activate_count, restart_count, valid_count, snapshot_count;
static int http_status = 200, active_slot, boot_slot;
static int read_timeouts, reconnect_ticks;
static bool drop_progress;
// 注入“已发出但未确认”的断线，分别覆盖掉线等待和快速换代两种时序。
static uint64_t generation_id = 12;
static const char *interrupt_at;
static int remaining_drops, offline_ticks;
static bool disconnect_on_receive;
static unsigned first_send;
static uint32_t interrupted_ticket;
static int64_t monotonic_ms, utc_seconds_test = 1790992801;
static esp_partition_t partitions[2] = {{"ota_0", 0x20000, 0x1f0000}, {"ota_1", 0x210000, 0x1f0000}};
static esp_ota_img_states_t image_states[2];
static unsigned char images[2][100000];
static unsigned written;
static char http_body = 'A';
static char messages[128][OTA_EVENT_BYTES];
static bool message_events[128];
// 调用真实 worker，在空闲等待点退回测试线程，避免只测手动串行调用的内部函数。
static jmp_buf idle;
static bool running_worker, hold_version;
static const char *during_write, *during_reboot;
static bool final_reply_tracked;
static uint32_t version_ticket;
static void (*worker_entry)(void *);

/** @brief 从固定测试分区提取索引，保证擦写只影响非运行槽位。 */
static int slot_index(const esp_partition_t *partition) { assert(partition == &partitions[0] || partition == &partitions[1]); return partition == &partitions[1]; }
/** @brief 模拟独立 OTA 状态分区，不访问设备凭据。 */
esp_err_t nvs_open_from_partition(const char *partition, const char *name, int mode, nvs_handle_t *handle) {
    assert(strcmp(partition, "ota_state") == 0 && strcmp(name, "ota") == 0 && mode == NVS_READWRITE); *handle = 2; return ESP_OK;
}
/** @brief 初始化状态分区时不自动擦除。 */
esp_err_t nvs_flash_init_partition(const char *partition) { assert(strcmp(partition, "ota_state") == 0); return ESP_OK; }
/** @brief 加载真实固件结构的持久化快照。 */
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *size)
{
    assert(handle == 2 && !strcmp(key, "execution"));
    if (!record_exists) return ESP_ERR_NVS_NOT_FOUND;
    if (value) {
        ++record_reads;
        assert(*size >= sizeof(stored_record));
        memcpy(value, &stored_record, sizeof(stored_record));
    }
    *size = stored_bytes;
    return ESP_OK;
}
/** @brief 保存上下文，允许注入 NVS 写入失败。 */
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size) { assert(handle == 2 && strcmp(key, "execution") == 0 && size == sizeof(stored_record)); if (commit_failure) return ESP_FAIL; memcpy(&stored_record, value, size); record_exists = true; return ESP_OK; }
/** @brief 模拟提交与故障，统计接单之前的持久化动作。 */
esp_err_t nvs_commit(nvs_handle_t handle)
{
    // 模拟 set_blob 已可读，但提交返回失败。不能假设错误一定意味着旧值仍在。
    assert(handle == 2);
    if (commit_failure || ++commits == fail_commit_at) return ESP_FAIL;
    return ESP_OK;
}
/** @brief 测试存储无需真实关闭资源。 */
void nvs_close(nvs_handle_t handle) { (void)handle; }
// 两条有限队列分别保存原文所有权和带代次的回执。
QueueHandle_t xQueueCreate(unsigned capacity, unsigned size)
{
    QueueHandle_t q = calloc(1, sizeof(*q) + capacity * size);
    assert(q);
    q->capacity = capacity;
    q->size = size;
    return q;
}
void vQueueDelete(QueueHandle_t q) { free(q); }
// 用锁状态检查最终关闸期间不会再接收等待重启即丢失的任务。
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return calloc(1, sizeof(int)); }
void vSemaphoreDelete(SemaphoreHandle_t lock) { free(lock); }
int xSemaphoreTake(SemaphoreHandle_t lock, unsigned timeout)
{
    (void)timeout;
    if (*lock) return 0;
    *lock = 1;
    return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t lock) { assert(*lock); *lock = 0; return pdTRUE; }
int xQueueSend(QueueHandle_t q, const void *value, unsigned timeout)
{
    assert(timeout == 0);
    if (q->count == q->capacity) return 0;
    memcpy(q->items + q->size * q->count++, value, q->size);
    return pdTRUE;
}
int xQueueReceive(QueueHandle_t q, void *value, unsigned timeout)
{
    if (running_worker && q == g_requests && !q->count && timeout) {
        // 已经从恢复流程转入常驻任务，下一轮不得再次生成恢复终态。
        worker_entry = ota_worker;
        longjmp(idle, 1);
    }
    if (q == g_publish_acks && disconnect_on_receive) {
        // 模拟旧会话的消息在途时掉线，第一次重连可能发生在下一次轮询之前。
        disconnect_on_receive = false;
        ++generation_id;
        connected = offline_ticks == 0;
        reconnect_ticks = offline_ticks;
        monotonic_ms += timeout;
        return 0;
    }
    if (!q->count) { monotonic_ms += timeout; return 0; }
    memcpy(value, q->items, q->size);
    memmove(q->items, q->items + q->size, q->size * --q->count);
    return pdTRUE;
}
/** @brief 检查 worker 配置，测试显式调用真实执行函数。 */
int xTaskCreate(void (*task)(void *), const char *name, uint32_t stack, void *arg, unsigned priority, TaskHandle_t *handle) { worker_entry = task; (void)name; (void)arg; (void)handle; assert(stack >= 12288 && priority == 4); return pdPASS; }
/** @brief 推进模拟时间，不执行真实睡眠。 */
void vTaskDelay(unsigned ticks)
{
    if (running_worker && !connected) longjmp(idle, 1);
    monotonic_ms += ticks;
    if (reconnect_ticks && !--reconnect_ticks) connected = true;
}
/** @brief 返回设备实际运行的槽位。 */
const esp_partition_t *esp_ota_get_running_partition(void) { return &partitions[active_slot]; }
/** @brief 返回非活动槽位，禁止下载覆盖当前应用。 */
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start) { (void)start; return &partitions[1 - active_slot]; }
/** @brief 按标签定位已保存目标槽位。 */
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label) { (void)type; (void)subtype; for (int i = 0; i < 2; ++i) if (strcmp(partitions[i].label, label) == 0) return &partitions[i]; return NULL; }
/** @brief 读取分区原始字节供真实 mbedTLS 摘要计算。 */
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *buffer, size_t size) { assert(offset + size <= 100000); memcpy(buffer, images[slot_index(partition)] + offset, size); return ESP_OK; }
/** @brief 模拟 ESP-IDF 镜像长度验证，网络字节和 Flash 摘要仍使用真实计算。 */
esp_err_t esp_image_verify(int mode, const esp_partition_pos_t *position, esp_image_metadata_t *metadata) { (void)mode; (void)position; metadata->image_len = 100000; return ESP_OK; }
/** @brief 返回测试镜像的真实版本元数据。 */
esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition, esp_app_desc_t *description) { memset(description, 0, sizeof(*description)); strcpy(description->version, slot_index(partition) == 0 ? "1.2.0" : "1.2.1"); strcpy(description->date, "Oct 03 2026"); strcpy(description->time, "12:00:00"); return ESP_OK; }
/** @brief 返回 bootloader 状态以检查启动确认和回滚。 */
esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition, esp_ota_img_states_t *state) { *state = image_states[slot_index(partition)]; return ESP_OK; }
/** @brief 模拟新固件本地自检成功后的确认。 */
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) { image_states[active_slot] = ESP_OTA_IMG_VALID; ++valid_count; return ESP_OK; }
/** @brief 模拟无法回滚；正常真实回退由下一次启动用例覆盖。 */
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) { return ESP_FAIL; }
/** @brief 擦除目标槽位，强制验证不擦写当前运行应用。 */
esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t size, esp_ota_handle_t *handle) { int slot = slot_index(partition); assert(slot != active_slot && size == 100000); memset(images[slot], 0, 100000); written = 0; *handle = (unsigned)slot + 1; return ESP_OK; }
/** @brief 写入模拟目标槽位并统计实际擦写路径。 */
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *buffer, size_t size) { if (during_write) {
        assert(cubee_ota_submit(during_write, strlen(during_write)));
        during_write = NULL;
    }
    assert(handle - 1 != (unsigned)active_slot && written + size <= 100000); memcpy(images[handle - 1] + written, buffer, size); written += (unsigned)size; ++write_count; return ESP_OK; }
/** @brief 完整写入后验证 ESP-IDF 收尾入口被调用。 */
esp_err_t esp_ota_end(esp_ota_handle_t handle) { (void)handle; assert(written == 100000); return ESP_OK; }
/** @brief 写入失败时取消句柄，不修改启动选择。 */
esp_err_t esp_ota_abort(esp_ota_handle_t handle) { (void)handle; return ESP_OK; }
/** @brief 只有经过所有校验才能设置启动槽位。 */
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition) { boot_slot = slot_index(partition); image_states[boot_slot] = ESP_OTA_IMG_NEW; ++activate_count; return ESP_OK; }
/** @brief 测试目标未启用 Secure Boot。 */
bool esp_secure_boot_enabled(void) { return false; }
/** @brief 模拟真实启动原因。 */
int esp_reset_reason(void) { return ESP_RST_POWERON; }
/** @brief 记录重启请求，测试接着模拟新固件或旧槽位的下一次启动。 */
void esp_restart(void)
{
    assert(!g_requests->count && !cubee_ota_submit(g_ota->command, strlen(g_ota->command)));
    ++restart_count;
}
/** @brief HTTPS 证书包替身。 */
int esp_crt_bundle_attach(void *config) { (void)config; return 0; }
/** @brief 验证下载只使用证书校验和禁止重定向的 HTTPS 配置。 */
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) { assert(strncmp(config->url, "https://", 8) == 0 && config->crt_bundle_attach && config->disable_auto_redirect); return calloc(1, sizeof(struct ota_test_http)); }
/** @brief 模拟连接成功。 */
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int length) { assert(client && length == 0); return ESP_OK; }
/** @brief 返回与清单一致的原始包大小。 */
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client) { (void)client; return 100000; }
/** @brief 支持注入临时 URL 失效状态。 */
int esp_http_client_get_status_code(esp_http_client_handle_t client) { (void)client; return http_status; }
/** @brief 断言每次网络读取都有有限的剩余预算。 */
int esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout) { (void)client; assert(timeout > 0 && timeout <= 5000); return ESP_OK; }
/** @brief 返回测试固件字节，允许注入摘要损坏。 */
int esp_http_client_read(esp_http_client_handle_t client, char *buffer, int length) {
    if (read_timeouts && client->offset >= 4096) {
        --read_timeouts;
        monotonic_ms += 5000;
        return -ESP_ERR_HTTP_EAGAIN;
    }
    unsigned count = 100000 - client->offset; if (count > (unsigned)length) count = (unsigned)length; memset(buffer, corrupt_body ? 'C' : http_body, count); client->offset += count; return (int)count; }
/** @brief 只有全部原始字节读取后才认为 HTTP 完成。 */
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client) { return client->offset == 100000; }
/** @brief 关闭模拟连接。 */
esp_err_t esp_http_client_close(esp_http_client_handle_t client) { (void)client; return ESP_OK; }
/** @brief 释放 HTTP 句柄。 */
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) { free(client); return ESP_OK; }
// 只替代 IDF 外设与传输。签名、版本和存储状态机均使用组件实现。
static bool deny, stale, unhealthy;
int64_t esp_timer_get_time(void) { return monotonic_ms * 1000; }
void esp_fill_random(void *dest, size_t size) { memset(dest, 42, size); }
static int64_t clock_ms(void *ctx) { (void)ctx; return utc_seconds_test * 1000; }
static uint64_t session(void *ctx) { (void)ctx; return connected ? generation_id : 0; }
static bool acquire(void *ctx) { (void)ctx; return !deny; }
static void release(void *ctx) { (void)ctx; }
static bool self_test(void *ctx) { (void)ctx; return !unhealthy; }

static bool enqueue(void *ctx, uint64_t generation, cubee_ota_kind_t kind, const char *text, uint32_t ticket)
{
    (void)ctx;
    if (drop_progress && kind == CUBEE_OTA_EVENT && strstr(text, "\"progress\":2")) {
        connected = drop_progress = false;
        reconnect_ticks = 5;
        return false;
    }
    if (!connected) return false;
    assert(generation == generation_id && publish_count < 128 && strlen(text) < OTA_EVENT_BYTES);
    strcpy(messages[publish_count], text);
    message_events[publish_count++] = kind == CUBEE_OTA_EVENT;
    // 分别模拟首个 DONE 和进度的 PUBACK 丢失，检查新会话只接受自己的票据。
    if ((kind == CUBEE_OTA_EVENT || kind == CUBEE_OTA_ACK) && interrupt_at && strstr(text, interrupt_at)) {
        if (!interrupted_ticket) first_send = publish_count - 1;
        else {
            // 重发必须复用原始序号和内容，仅 MQTT 确认票据重新分配。
            assert(!strcmp(messages[first_send], text) && interrupted_ticket != ticket);
            cubee_ota_puback(generation - 1, interrupted_ticket);
        }
        interrupted_ticket = ticket;
        if (remaining_drops > 0) {
            --remaining_drops;
            disconnect_on_receive = true;
            return true;
        }
    }
    if (kind == CUBEE_OTA_VERSION) {
        ++snapshot_count;
        version_ticket = ticket;
        if (hold_version) return true;
    }
    if (during_reboot && kind == CUBEE_OTA_EVENT && strstr(text, "REBOOTING")) {
        assert(cubee_ota_submit(during_reboot, strlen(during_reboot)));
        during_reboot = NULL;
    }
    if (kind == CUBEE_OTA_ACK && strstr(text, "BUSY") && ticket) final_reply_tracked = true;
    cubee_ota_puback(stale ? 11 : generation, ticket);
    return true;
}

static const cubee_ota_config_t config = {
    .device_id = "test-device", .product_key = "TESTPRODUCT", .hardware_model = "TEST-BOARD",
    .chip_model = "ESP32-C3", .slot_limit = 0x1f0000, .public_key_pem = CUBEE_OTA_PUBLIC_KEY_PEM,
    .session = session, .utc_ms = clock_ms, .publish = enqueue,
    .acquire = acquire, .release = release, .self_test = self_test
};

/** @brief 清除 RAM 模拟真实重启；持久化任务与设备身份保持原值。 */
static bool try_reboot(void)
{
    vSemaphoreDelete(g_submit_gate);
    free(g_requests); free(g_publish_acks);
    g_submit_gate = NULL; g_requests = NULL; g_publish_acks = NULL;
    g_reserved = false;
    g_acceptance = (receipt_t){0};
    free(g_ota); g_ota = NULL; g_ota_ready = false; g_ota_busy = false; g_storage_failed = false;
    g_version_pending = false; g_replay_terminal = false;
    memset(g_recovery_status, 0, sizeof(g_recovery_status)); g_recovery_error = NULL; g_recovery_message = NULL;
    if (cubee_ota_init(&config)) return true;
    // init 失败已释放启动资源，下一轮模拟重启不能重复释放。
    g_submit_gate = NULL; g_requests = NULL; g_publish_acks = NULL;
    return false;
}

static void reboot_ram(void)
{
    assert(try_reboot());
}
/** @brief 重置每组测试，并保留已迁移的设备身份。 */
static void reset_case(void)
{
    record_reads = fail_commit_at = fail_allocation = 0;
    generation_id = 12; interrupt_at = NULL; interrupted_ticket = 0;
    remaining_drops = offline_ticks = reconnect_ticks = 0;
    disconnect_on_receive = false;
    stored_bytes = sizeof(stored_record);
    hold_version = false;
    during_write = during_reboot = NULL;
    final_reply_tracked = false;
    version_ticket = 0;
    deny = stale = unhealthy = false; record_exists = false; commit_failure = false; corrupt_body = false; connected = true; http_status = 200;
    publish_count = write_count = activate_count = restart_count = valid_count = snapshot_count = commits = 0;
    active_slot = boot_slot = 0; http_body = 'A'; monotonic_ms = 0; utc_seconds_test = 1790992801;
    image_states[0] = image_states[1] = ESP_OTA_IMG_VALID;
    memset(images[0], 'B', 100000); memset(images[1], 'A', 100000); memset(messages, 0, sizeof(messages));
    reboot_ram();
}
/** @brief 加载包含真实签名的测试命令。 */
static char *load_command(const char *directory, const char *name)
{
    char path[1024]; snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "rb"); assert(file); fseek(file, 0, SEEK_END); long size = ftell(file); rewind(file);
    char *command = calloc((size_t)size + 1, 1); assert(command); assert(fread(command, 1, (size_t)size, file) == (size_t)size); fclose(file); return command;
}
/** @brief 检查最近终态事件，避免把 ACCEPTED 或重启请求当成成功。 */
static void expect_terminal(const char *status)
{
    cJSON *event = cubee_ota_json_parse(g_ota->terminal_event, strlen(g_ota->terminal_event)); assert(event);
    cJSON *params = cJSON_GetObjectItemCaseSensitive(event, "params");
    cJSON *module = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(params, "modules"), 0);
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(module, "status")->valuestring, status) == 0);
    int64_t package_id;
    assert(cubee_ota_json_integer(module, "packageId", g_ota->package_id, g_ota->package_id, &package_id));
    assert(cubee_ota_json_integer(params, "taskId", g_ota->task_id, g_ota->task_id, &package_id));
    assert(cubee_ota_json_integer(params, "deviceTaskId", g_ota->device_task_id, g_ota->device_task_id, &package_id));
    cJSON_Delete(event);
}
/** @brief 验证接单、重复命令、真实安装和新固件启动确认的完整路径。 */
static void test_upgrade_and_recovery(const char *command)
{
    reset_case(); receive_command(command, strlen(command)); assert(g_ota_busy && commits > 0 && write_count == 0);
    assert(strstr(messages[0], "\"code\":\"ACCEPTED\""));
    char accepted[512]; strcpy(accepted, messages[0]);
    ++utc_seconds_test; receive_command(command, strlen(command)); assert(strcmp(accepted, messages[1]) == 0);
    execute_install(); assert(activate_count == 1 && restart_count == 1 && boot_slot == 1 && g_ota->phase == OTA_REBOOTING && g_ota->terminal_event[0] == '\0');
    // 普通指令结束先于第一条下载进度，此时还不能把镜像判为升级成功。
    cJSON *done = cJSON_Parse(messages[2]);
    assert(done && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(done, "ok")));
    assert(!strcmp(cJSON_GetObjectItemCaseSensitive(done, "code")->valuestring, "DONE"));
    assert(!strcmp(cJSON_GetObjectItemCaseSensitive(done, "reqId")->valuestring, g_ota->req_id));
    cJSON_Delete(done);
    assert(!strcmp(messages[2], stored_record.accepted_ack) && message_events[3] && strstr(messages[3], "DOWNLOADING"));
    uint32_t before_seq = g_ota->event_seq;
    active_slot = 1; image_states[1] = ESP_OTA_IMG_PENDING_VERIFY; reboot_ram();
    assert(strcmp(g_recovery_status, "SUCCESS") == 0 && valid_count == 1 && !cubee_ota_version_report_ready());
    complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message);
    assert(g_ota->event_seq > before_seq && g_ota->progress == 100); expect_terminal("SUCCESS");
    unsigned previous_writes = write_count; utc_seconds_test += 1000;
    receive_command(command, strlen(command)); assert(write_count == previous_writes && stored_record.phase == OTA_TERMINAL);
    assert(!strcmp(messages[publish_count - 1], messages[2]));
    puts("PASS: saved acceptance, command completion, deduplication, installation and boot confirmation");
}
/** @brief 验证 bootloader 回退后报告真实旧版本，序号和进度跨重启不倒退。 */
static void test_rollback(const char *command)
{
    reset_case(); receive_command(command, strlen(command)); execute_install();
    uint32_t before_seq = g_ota->event_seq; image_states[1] = ESP_OTA_IMG_ABORTED; reboot_ram();
    assert(strcmp(g_recovery_status, "ROLLED_BACK") == 0 && strcmp(g_version.version, "1.2.0") == 0);
    complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message);
    assert(g_ota->event_seq == before_seq + 2 && g_ota->progress == 90); expect_terminal("ROLLED_BACK");
    puts("PASS: actual old-slot rollback and monotonic recovery reports");
}
/** @brief 重放两次实机失败，验证进度确认跨连接恢复且不会再次写入已下载镜像。 */
static void test_phase_reconnect(const char *command)
{
    reset_case(); receive_command(command, strlen(command)); execute_install();
    unsigned writes = write_count, events = stored_record.event_seq;
    assert(writes && activate_count == 1);
    const char *checkpoints[] = {"\"progress\":0", "\"progress\":2", "\"progress\":4",
                                 "VERIFYING", "INSTALLING", "REBOOTING"};
    for (unsigned i = 0; i < sizeof(checkpoints) / sizeof(checkpoints[0]); ++i) {
        reset_case();
        interrupt_at = checkpoints[i];
        // 超过原来的 30 秒恢复窗口。安装阶段单独验证快速重连后连续两次换代。
        remaining_drops = i == 4 ? 2 : 1;
        offline_ticks = i == 4 ? 0 : 225;
        receive_command(command, strlen(command)); execute_install();
        assert(interrupted_ticket && !remaining_drops && connected);
        assert(generation_id == (i == 4 ? 14 : 13));
        assert(write_count == writes && activate_count == 1 && restart_count == 1);
        assert(stored_record.event_seq == events && stored_record.event_count == 0);
        // 0% 与 DONE 共用检查点，首条进度重发前也会补发同一条 DONE。
        if (i == 0) assert(!strcmp(messages[first_send - 1], messages[first_send + 1]));
        assert(!strcmp(messages[first_send], messages[first_send + (i == 0 ? 2 : 1)]));
    }

    // 失联一直持续到执行预算耗尽，未确认的重启进度必须排在失败终态之前。
    reset_case(); interrupt_at = "REBOOTING"; remaining_drops = 1; offline_ticks = 10000;
    receive_command(command, strlen(command));
    int64_t budget_ms = (g_ota->expires_at - utc_seconds_test) * 1000;
    execute_install();
    assert(!connected && !activate_count && !restart_count && boot_slot == active_slot);
    assert(monotonic_ms >= budget_ms && monotonic_ms < budget_ms + 200);
    assert(stored_record.event_count == 2 && strstr(stored_record.events[0], "REBOOTING"));
    assert(strstr(stored_record.events[1], "PROGRESS_DELIVERY_FAILED"));
    // 下载中离线允许继续读流，超时后仍需留出一格持久化失败终态。
    reset_case(); interrupt_at = "\"progress\":2"; remaining_drops = 1; offline_ticks = 10000;
    receive_command(command, strlen(command)); execute_install();
    assert(write_count == writes && !activate_count && !restart_count);
    assert(stored_record.event_count == OTA_OUTBOX_SIZE);
    assert(strstr(stored_record.events[OTA_OUTBOX_SIZE - 1], "PROGRESS_DELIVERY_FAILED"));
    puts("PASS: OTA progress survives reconnect, preserves identity and never activates without confirmation");
}
/** @brief 摘要不符、URL 失效和上下文写入失败均不得激活目标固件。 */
static void test_failures(const char *command)
{
    // 收到首包后短暂超时、进度发布时断线，恢复后只能激活一次；持续超时不能激活。
    reset_case(); read_timeouts = 2; drop_progress = true;
    receive_command(command, strlen(command)); execute_install();
    assert(!read_timeouts && !drop_progress && connected && activate_count == 1 && restart_count == 1);
    reset_case(); read_timeouts = 7; receive_command(command, strlen(command)); execute_install();
    assert(!activate_count && read_timeouts == 1 && strstr(g_ota->terminal_event, "DOWNLOAD_TIMEOUT"));
    read_timeouts = 0;
    reset_case(); corrupt_body = true; receive_command(command, strlen(command)); execute_install();
    assert(activate_count == 0 && restart_count == 0 && active_slot == 0); expect_terminal("FAILED"); assert(strstr(g_ota->terminal_event, "SHA256_MISMATCH"));
    reset_case(); http_status = 403; receive_command(command, strlen(command)); execute_install();
    assert(write_count == 0 && activate_count == 0); expect_terminal("FAILED"); assert(strstr(g_ota->terminal_event, "DOWNLOAD_URL_EXPIRED"));
    reset_case(); commit_failure = true; receive_command(command, strlen(command));
    assert(g_storage_failed && !record_exists && write_count == 0 && activate_count == 0);
    puts("PASS: corrupt download, expired URL and persistence failure keep old app");
}
/** @brief 模拟下载中掉电，并检查断网补报保持原始信封身份和内容。 */
static void test_interruption_and_outbox(const char *command)
{
    reset_case(); receive_command(command, strlen(command));
    g_ota->phase = OTA_DOWNLOADING; assert(queue_report("DOWNLOADING", 20, NULL, NULL));
    char pending[OTA_EVENT_BYTES]; strcpy(pending, g_ota->events[0]);
    connected = false; assert(!drain_reports(monotonic_ms + 1000)); assert(strcmp(pending, g_ota->events[0]) == 0);
    connected = true; reboot_ram(); assert(strcmp(g_recovery_status, "FAILED") == 0);
    complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message); expect_terminal("FAILED"); assert(g_ota->progress == 20);
    assert(drain_reports(monotonic_ms + 1000) && g_ota->event_count == 0 && strcmp(pending, messages[publish_count - 2]) == 0);
    puts("PASS: interrupted update recovery and stable offline event replay");
}
/** @brief 验证刷新 URL 和请求身份不产生新 worker，冲突计划及过期预算不允许开始擦写。 */
static void test_redelivery_and_budget(const char *command)
{
    reset_case(); receive_command(command, strlen(command));
    cJSON *root = cubee_ota_json_parse(command, strlen(command)); assert(root);
    cJSON *payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
    cJSON_DeleteItemFromObjectCaseSensitive(root, "reqId"); cJSON_AddStringToObject(root, "reqId", "new-\"request");
    cJSON_DeleteItemFromObjectCaseSensitive(payload, "reqId"); cJSON_AddStringToObject(payload, "reqId", "new-\"request");
    cJSON *module = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(payload, "modules"), 0);
    cJSON_DeleteItemFromObjectCaseSensitive(module, "downloadUrl"); cJSON_AddStringToObject(module, "downloadUrl", "https://example.invalid/refreshed.bin");
    char *refreshed = cJSON_PrintUnformatted(root); assert(refreshed);
    receive_command(refreshed, strlen(refreshed));
    assert(g_ota->phase == OTA_QUEUED && write_count == 0 && strcmp(g_ota->req_id, "new-\"request") == 0);
    cJSON *ack = cJSON_Parse(messages[publish_count - 1]); assert(ack && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ack, "ok"))); cJSON_Delete(ack);
    uint32_t attempt = g_ota->attempt;
    cJSON_DeleteItemFromObjectCaseSensitive(module, "sha256"); cJSON_AddStringToObject(module, "sha256", "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc");
    char *conflict = cJSON_PrintUnformatted(root); receive_command(conflict, strlen(conflict));
    assert(g_ota->attempt == attempt && write_count == 0 && strcmp(g_ota->command, refreshed) == 0);
    cJSON_free(conflict); cJSON_free(refreshed); cJSON_Delete(root);
    utc_seconds_test += 601; execute_install(); assert(write_count == 0 && activate_count == 0); expect_terminal("FAILED");
    puts("PASS: URL/request rebinding, escaped ACK, conflict rejection and saved timeout budget");
}
/** @brief 新镜像字节损坏且无法回退时，不能把版本号相符当作启动成功。 */
static void test_boot_failure(const char *command)
{
    reset_case(); receive_command(command, strlen(command)); execute_install();
    active_slot = 1; image_states[1] = ESP_OTA_IMG_PENDING_VERIFY; images[1][0] = 'C'; reboot_ram();
    assert(strcmp(g_recovery_status, "ROLLBACK_FAILED") == 0 && valid_count == 0);
    complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message); expect_terminal("ROLLBACK_FAILED");
    puts("PASS: actual startup digest failure never reports SUCCESS");
}

/** @brief 从高版本开始降级，重复接单不重复刷写，低版本启动后按真实摘要确认成功。 */
static void test_downgrade_and_recovery(const char *command)
{
    reset_case(); active_slot = boot_slot = 1; http_body = 'B'; reboot_ram();
    receive_command(command, strlen(command)); assert(g_ota_busy && write_count == 0 && g_ota->phase == OTA_QUEUED);
    assert(strcmp(g_ota->source_version, "1.2.1") == 0 && strcmp(g_ota->target_version, "1.2.0") == 0);
    receive_command(command, strlen(command)); assert(write_count == 0);
    execute_install(); assert(activate_count == 1 && restart_count == 1 && boot_slot == 0 && active_slot == 1);
    active_slot = 0; image_states[0] = ESP_OTA_IMG_PENDING_VERIFY; reboot_ram();
    assert(strcmp(g_recovery_status, "SUCCESS") == 0 && strcmp(g_version.version, "1.2.0") == 0 && valid_count == 1);
    assert(strcmp(g_version.sha256, g_ota->target_sha) == 0 && stored_record.format == 1);
    assert(complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message)); expect_terminal("SUCCESS");
    receive_command(command, strlen(command)); assert(activate_count == 1 && restart_count == 1);
    puts("PASS: signed downgrade, inactive-slot install, deduplication and lower-version boot confirmation");
}

/** @brief 降级启动失败仍回到来源高版本；下载损坏或掉电不得把低版本报告为成功。 */
static void test_downgrade_failures(const char *command)
{
    reset_case(); active_slot = boot_slot = 1; http_body = 'B'; reboot_ram();
    receive_command(command, strlen(command)); execute_install();
    image_states[0] = ESP_OTA_IMG_ABORTED; reboot_ram();
    assert(strcmp(g_recovery_status, "ROLLED_BACK") == 0 && strcmp(g_version.version, "1.2.1") == 0);
    assert(complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message)); expect_terminal("ROLLED_BACK");
    reset_case(); active_slot = boot_slot = 1; http_body = 'B'; corrupt_body = true; reboot_ram();
    receive_command(command, strlen(command)); execute_install();
    assert(activate_count == 0 && restart_count == 0 && active_slot == 1); expect_terminal("FAILED");
    assert(strstr(g_ota->terminal_event, "SHA256_MISMATCH"));
    reset_case(); active_slot = boot_slot = 1; http_body = 'B'; reboot_ram();
    receive_command(command, strlen(command)); reboot_ram();
    assert(strcmp(g_recovery_status, "FAILED") == 0 && strcmp(g_version.version, "1.2.1") == 0 && write_count == 0);
    assert(complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message)); expect_terminal("FAILED");
    puts("PASS: downgrade rollback to higher source, corrupt body and power interruption");
}

/** @brief 未签署降级许可时必须在任何擦写和任务持久化之前返回拒绝。 */
static void test_downgrade_rejection(const char *command)
{
    reset_case(); active_slot = boot_slot = 1; http_body = 'B'; reboot_ram();
    receive_command(command, strlen(command));
    assert(!g_ota_busy && !record_exists && write_count == 0 && activate_count == 0 && restart_count == 0);
    assert(publish_count == 1 && strstr(messages[0], "SAFETY_LIMIT"));
    puts("PASS: unauthorized downgrade rejected before flash and persistence");
}

/** @brief 连续两轮执行升降级，每个阶段使用新的任务身份，待终态和版本快照发送后再接单。 */
static void test_ab_cycles(const char *upgrade, const char *downgrade)
{
    reset_case();
    for (int step = 0; step < 4; ++step) {
        const char *template = step % 2 == 0 ? upgrade : downgrade;
        cJSON *root = cubee_ota_json_parse(template, strlen(template)); assert(root);
        cJSON *payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
        cJSON_DeleteItemFromObjectCaseSensitive(payload, "taskId");
        cJSON_DeleteItemFromObjectCaseSensitive(payload, "deviceTaskId");
        assert(cubee_ota_json_add_integer(payload, "taskId", INT64_MAX - step));
        assert(cubee_ota_json_add_integer(payload, "deviceTaskId", 9007199254740995LL + step));
        char *command = cJSON_PrintUnformatted(root); assert(command);
        http_body = step % 2 == 0 ? 'A' : 'B';
        receive_command(command, strlen(command)); assert(g_ota_busy && g_ota->phase == OTA_QUEUED);
        int source_slot = active_slot;
        execute_install(); assert(boot_slot == 1 - source_slot && restart_count == (unsigned)step + 1);
        active_slot = boot_slot; image_states[active_slot] = ESP_OTA_IMG_PENDING_VERIFY; reboot_ram();
        assert(strcmp(g_recovery_status, "SUCCESS") == 0);
        assert(strcmp(g_version.version, step % 2 == 0 ? "1.2.1" : "1.2.0") == 0);
        assert(complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message)); expect_terminal("SUCCESS");
        assert(drain_reports(monotonic_ms + 5000));
        assert(wait_published(publish_version(), monotonic_ms + 5000)); g_version_pending = false;
        assert(!g_ota_busy && !g_ota->event_count && strcmp(g_config.device_id, "test-device") == 0);
        cJSON_free(command); cJSON_Delete(root); ++utc_seconds_test;
    }
    assert(activate_count == 4 && valid_count == 4 && active_slot == 0);
    puts("PASS: two upgrade/downgrade cycles preserve identity, task recovery and actual versions");
}
// 入口只做有界复制，旧连接的通知不能授权擦写。产品互斥和自检均应生效。
static void test_adapter(const char *command)
{
    reset_case();
    assert(!cubee_ota_submit(command, 8193));
    assert(cubee_ota_submit(command, strlen(command)) && cubee_ota_submit(command, strlen(command)));
    assert(!cubee_ota_submit(command, strlen(command)) && !commits && !publish_count);
    request_t *r;
    deny = true;
    for (int i = 0; i < 2; ++i) {
        assert(xQueueReceive(g_requests, &r, 0));
        receive_command(r->data, r->length);
        free(r);
    }
    assert(!commits && strstr(messages[0], "BUSY"));
    reset_case();
    cJSON *root = cubee_ota_json_parse(command, strlen(command));
    assert(cJSON_AddStringToObject(cJSON_AddObjectToObject(root, "extensions"), "ephemeral", "volatile-only"));
    char *extra = cJSON_PrintUnformatted(root);
    receive_command(extra, strlen(extra));
    assert(record_exists && !strstr(stored_record.command, "volatile-only") &&
           stored_record.device_task_id == 9007199254740995LL);
    unsigned before = commits;
    receive_command(extra, strlen(extra));
    assert(commits == before);
    cJSON_free(extra);
    cJSON_Delete(root);
    reset_case();
    stale = true;
    receive_command(command, strlen(command));
    execute_install();
    assert(!write_count && !activate_count);
    expect_terminal("FAILED");
    reset_case();
    receive_command(command, strlen(command));
    execute_install();
    active_slot = 1;
    image_states[1] = ESP_OTA_IMG_PENDING_VERIFY;
    unhealthy = true;
    reboot_ram();
    assert(!valid_count && !strcmp(g_recovery_status, "ROLLBACK_FAILED"));
    assert(complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message));
    service_reports();
    assert(snapshot_count == 1 && strstr(messages[publish_count - 1], g_version.sha256));
    assert(strstr(messages[publish_count - 2], "ROLLBACK_FAILED"));
    assert(!cubee_version_report(&g_version, 0));
    cubee_version_t plain;
    assert(cubee_version_init(&plain, "TEST-BOARD", "ESP32-C3", false));
    char *report = cubee_version_report(&plain, utc_seconds_test);
    assert(report && !strstr(report, "sha256") && strstr(report, plain.boot_id));
    cJSON_free(report);
    puts("PASS: bounded handoff, session, exclusion, self-test and version reporting");
}

// 仅从 IDF 替身中的空闲等待退回，所有原文、安装计划和 HTTP 句柄已经释放。
static void run_worker(void)
{
    running_worker = true;
    if (!setjmp(idle)) worker_entry(NULL);
    running_worker = false;
}

// 真实自检成功但平台离线。设备必须能重新配网，恢复后再按顺序补报。
static void test_offline_boot(const char *command)
{
    reset_case();
    receive_command(command, strlen(command));
    execute_install();
    active_slot = 1;
    image_states[1] = ESP_OTA_IMG_PENDING_VERIFY;
    connected = false;
    utc_seconds_test = 0;
    reboot_ram();
    run_worker();
    assert(valid_count == 1 && !cubee_ota_busy() && !cubee_ota_version_report_ready());
    assert(stored_record.phase == OTA_REBOOTING);
    unsigned start = publish_count;
    connected = true;
    utc_seconds_test = 1790992802;
    run_worker();
    assert(stored_record.phase == OTA_TERMINAL && cubee_ota_version_report_ready());
    assert(publish_count == start + 2 && strstr(messages[start], "SUCCESS"));
    assert(strstr(messages[start + 1], "versionInfo") && activate_count == 1);
    // 已核对来源镜像的启动回滚也允许本地配网，恢复报告仍需先于版本。
    reset_case();
    receive_command(command, strlen(command));
    execute_install();
    image_states[1] = ESP_OTA_IMG_ABORTED;
    connected = false;
    reboot_ram();
    assert(!cubee_ota_busy() && !cubee_ota_version_report_ready());
    assert(!strcmp(g_recovery_status, "ROLLED_BACK"));
    connected = true;
    hold_version = true;
    run_worker();
    assert(!cubee_ota_busy() && !cubee_ota_version_report_ready());
    assert(strstr(messages[publish_count - 3], "ROLLBACKING"));
    assert(strstr(messages[publish_count - 2], "ROLLED_BACK"));
    assert(strstr(messages[publish_count - 1], "versionInfo"));
    const unsigned before_confirmation = publish_count;
    cubee_ota_puback(12, version_ticket);
    run_worker();
    assert(cubee_ota_version_report_ready() && publish_count == before_confirmation);

    // 自检未通过且回滚失败时，不能误判为已经安全恢复。
    reset_case();
    receive_command(command, strlen(command));
    execute_install();
    active_slot = 1;
    image_states[1] = ESP_OTA_IMG_PENDING_VERIFY;
    unhealthy = true;
    connected = false;
    reboot_ram();
    assert(!valid_count && cubee_ota_busy() && !cubee_ota_version_report_ready());
    puts("PASS: offline boot unlocks provisioning before ordered terminal and version replay");
}

// 两个合法任务先后进入同一队列，以及下载中重投。第二个请求不能留在易失队列里等重启。
static void test_worker_requests(const char *command)
{
    cJSON *root = cubee_ota_json_parse(command, strlen(command));
    cJSON *payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
    cJSON_DeleteItemFromObjectCaseSensitive(root, "reqId");
    cJSON_DeleteItemFromObjectCaseSensitive(payload, "reqId");
    assert(cJSON_AddStringToObject(root, "reqId", "second") && cJSON_AddStringToObject(payload, "reqId", "second"));
    // 同一任务刷新投递身份，只更新接单绑定，不能按另一任务拒绝或重刷。
    char *delivery = cJSON_PrintUnformatted(root);
    assert(delivery);
    reset_case();
    assert(cubee_ota_submit(command, strlen(command)));
    assert(cubee_ota_submit(delivery, strlen(delivery)));
    run_worker();
    assert(activate_count == 1 && restart_count == 1 && !strcmp(stored_record.req_id, "second"));
    assert(strstr(messages[2], "ACCEPTED") && strstr(messages[2], "second"));
    assert(strstr(messages[3], "DONE") && strstr(messages[3], "second"));
    // 同一执行在下载中换绑新 reqId，重放已进入升级的结果，不能退回排队状态。
    reset_case();
    during_write = delivery;
    assert(cubee_ota_submit(command, strlen(command)));
    run_worker();
    assert(restart_count == 1 && activate_count == 1 && !during_write);
    assert(strstr(stored_record.accepted_ack, "DONE") && strstr(stored_record.accepted_ack, "second"));
    cJSON_free(delivery);

    cJSON_DeleteItemFromObjectCaseSensitive(payload, "deviceTaskId");
    assert(cubee_ota_json_add_integer(payload, "deviceTaskId", 9007199254740996LL));
    char *other = cJSON_PrintUnformatted(root);
    assert(other);
    cJSON_Delete(root);
    for (int late = 0; late <= 1; ++late) {
        reset_case();
        assert(cubee_ota_submit(command, strlen(command)));
        const char *queued = late ? command : other;
        assert(cubee_ota_submit(queued, strlen(queued)));
        during_write = late ? other : command;
        run_worker();
        int accepts = 0, dones = 0, conflicts = 0;
        for (unsigned i = 0; i < publish_count; ++i) {
            if (strstr(messages[i], "ACCEPTED")) ++accepts;
            if (strstr(messages[i], "DONE")) ++dones;
            if (strstr(messages[i], "second") && strstr(messages[i], "BUSY")) ++conflicts;
        }
        assert(restart_count == 1 && activate_count == 1 && accepts == 1 + late && dones == 2 - late && conflicts == 1);
        assert(!g_requests->count && !during_write);
    }
    reset_case();
    during_reboot = other;
    assert(cubee_ota_submit(command, strlen(command)));
    run_worker();
    assert(!during_reboot && final_reply_tracked && !g_publish_acks->count && restart_count == 1);
    cJSON_free(other);
    puts("PASS: competing commands get BUSY and matching redeliveries replay before reboot");
}

// 常规启动快照可以异步等确认，不能占用升级接单预算。迟到的版本票据不能确认安装。
static void test_version_does_not_block(const char *command)
{
    reset_case();
    hold_version = true;
    run_worker();
    assert(!monotonic_ms && snapshot_count == 1 && !cubee_ota_version_report_ready());
    run_worker();
    assert(snapshot_count == 1);
    cubee_ota_puback(11, version_ticket);
    run_worker();
    assert(!cubee_ota_version_report_ready());
    monotonic_ms += 5000;
    run_worker();
    assert(snapshot_count == 2 && !cubee_ota_version_report_ready());
    cubee_ota_puback(12, version_ticket);
    run_worker();
    assert(cubee_ota_version_report_ready());
    reset_case();
    hold_version = true;
    run_worker();
    assert(cubee_ota_submit(command, strlen(command)));
    run_worker();
    assert(!monotonic_ms && activate_count == 1 && restart_count == 1);
    assert(strstr(messages[1], "ACCEPTED"));
    puts("PASS: delayed initial version PUBACK does not block admission");
}

// 同一份 100000 字节固件、相同的下载分块和报告次数下，对比格式 1 的整条提交。
// 只统计传给 NVS 的有效载荷，不把它当作物理擦写次数或 Flash 寿命。
static void test_storage_budget(const char *command)
{
    reset_case();
    receive_command(command, strlen(command));
    execute_install();
    assert(activate_count == 1 && restart_count == 1);
    assert(stored_record.format == 1 && stored_record.phase == OTA_REBOOTING);
    assert(stored_record.event_count == 0 && stored_record.event_seq == 6);
    active_slot = 1;
    image_states[1] = ESP_OTA_IMG_PENDING_VERIFY;
    reboot_ram();
    run_worker();
    assert(stored_record.phase == OTA_TERMINAL && !stored_record.event_count);
    assert(stored_record.event_seq == 7 && cubee_ota_version_report_ready());
    assert(publish_count == 10 && strstr(messages[8], "SUCCESS") && strstr(messages[9], "versionInfo"));
    assert(sizeof(stored_record) == 20032 && commits <= 10);
    assert(sizeof(cubee_ota_plan_t) <= 3072);
    printf("PASS: storage %u commits, %zu NVS bytes, %zu plan bytes\n",
           commits, commits * sizeof(stored_record), sizeof(cubee_ota_plan_t));
}

// 在中间阶段 PUBACK 已返回、下一份快照尚未写入时模拟断电。
// 原报告必须逐字节重放，之后只补中断终态和真实版本，禁止继续擦写或重复接单。
static void test_checkpoint_power_cut(const char *command)
{
    const ota_phase_t phases[] = {OTA_DOWNLOADING, OTA_VERIFYING, OTA_INSTALLING};
    const char *names[] = {"DOWNLOADING", "VERIFYING", "INSTALLING"};
    const unsigned progress[] = {20, 70, 80};
    for (size_t i = 0; i < sizeof(phases) / sizeof(phases[0]); ++i) {
        reset_case();
        receive_command(command, strlen(command));
        assert(wait_published(g_acceptance, monotonic_ms + 1000));
        assert(enter_phase(phases[i], names[i], progress[i], monotonic_ms + 1000));
        assert(!g_ota->event_count && stored_record.event_count == 1 && commits == 2);
        assert(!strcmp(messages[1], stored_record.events[0]));
        reboot_ram();
        run_worker();
        assert(!strcmp(messages[2], messages[1]) && strstr(messages[3], "INTERRUPTED"));
        assert(strstr(messages[4], "versionInfo") && stored_record.event_seq == 2);
        assert(stored_record.phase == OTA_TERMINAL && !stored_record.event_count);
        assert(!write_count && !activate_count && !restart_count && !g_ota);
    }
    // 包括 REBOOTING 进度与其确认的任一提交失败都不能切换槽位，禁止追加覆盖。
    for (unsigned step = 1; step <= 8; ++step) {
        reset_case();
        fail_commit_at = step;
        receive_command(command, strlen(command));
        if (!g_storage_failed) execute_install();
        assert(g_storage_failed && cubee_ota_busy() && commits == step);
        assert(!activate_count && !restart_count && !boot_slot);
        if (step == 1) assert(!write_count && !strstr(messages[0], "ACCEPTED"));
        if (step == 2) assert(!write_count && publish_count == 1 && strstr(messages[0], "ACCEPTED"));
        unsigned writes = write_count;
        reboot_ram();
        run_worker();
        assert(strstr(stored_record.terminal_event, "INTERRUPTED") && writes == write_count);
    }
    // 新镜像已通过自检，提交终态或提交其确认时断电。模拟新值已写入的情况，
    // 下一次启动必须沿用原终态，不能改写事件身份或再次选择槽位。
    for (unsigned step = 9; step <= 10; ++step) {
        reset_case();
        receive_command(command, strlen(command));
        execute_install();
        assert(activate_count == 1 && commits == 8);
        active_slot = 1;
        image_states[1] = ESP_OTA_IMG_PENDING_VERIFY;
        reboot_ram();
        fail_commit_at = step;
        bool saved = complete_recovery(g_recovery_status, g_recovery_error, g_recovery_message);
        if (saved) service_reports();
        assert(g_storage_failed && commits == step && !snapshot_count);
        assert(stored_record.phase == OTA_TERMINAL && strstr(stored_record.terminal_event, "SUCCESS"));
        char terminal[OTA_EVENT_BYTES];
        strcpy(terminal, stored_record.terminal_event);
        reboot_ram();
        run_worker();
        assert(!strcmp(messages[publish_count - 2], terminal));
        assert(strstr(messages[publish_count - 1], "versionInfo"));
        assert(!g_ota && activate_count == 1 && valid_count == 1 && stored_record.event_seq == 7);
    }
    puts("PASS: power cut after progress PUBACK and failures at all ten commits");
}

// 首次启动和终态结算后都不保留大块记录。重连直接使用已冻结的终态，只有新命令需要读盘。
static void test_idle_record(const char *command)
{
    reset_case();
    assert(!g_ota && !record_reads);
    fail_allocation = sizeof(stored_record);
    receive_command(command, strlen(command));
    assert(!g_reserved && !cubee_ota_busy() && !record_exists && strstr(messages[0], "SAFETY_LIMIT"));
    fail_allocation = 0;
    receive_command(command, strlen(command));
    assert(g_ota && g_reserved);
    http_status = 403;
    execute_install();
    assert(g_ota && g_ota->event_count);
    run_worker();
    assert(!g_ota && !record_reads && !strcmp(g_last_terminal, stored_record.terminal_event));
    const unsigned settled = commits;
    reboot_ram();
    assert(!g_ota && record_reads == 1);
    run_worker();
    assert(!strcmp(messages[publish_count - 2], stored_record.terminal_event));
    // 模拟另一次建立会话，终态不能因已释放原合同而消失。
    g_report_session = 0;
    run_worker();
    assert(!g_ota && record_reads == 1 && commits == settled);
    assert(!strcmp(messages[publish_count - 2], stored_record.terminal_event));
    assert(strstr(messages[publish_count - 1], "versionInfo"));
    // 完全相同的重投无需新计划，给计划分配注入失败仍能重放原接单结果。
    fail_allocation = sizeof(cubee_ota_plan_t);
    assert(cubee_ota_submit(command, strlen(command)));
    run_worker();
    fail_allocation = 0;
    assert(!g_ota && record_reads == 2 && commits == settled && !write_count);
    assert(!strcmp(messages[publish_count - 3], stored_record.accepted_ack));
    assert(!strcmp(messages[publish_count - 2], stored_record.terminal_event));
    // 空闲期间旧记录不可读时，严禁当作首次接单或自动重置分区。
    record_exists = false;
    receive_command(command, strlen(command));
    assert(!g_ota && g_storage_failed && commits == settled && !record_exists);
    puts("PASS: idle RAM release, duplicate admission and reconnect replay without extra reads");
}

// 格式未知、长度异常、错误字段和缺少字符串终止符均应保留现场，不允许擦写镜像。
static void test_bad_record(const char *command)
{
    for (int fault = 0; fault < 6; ++fault) {
        reset_case();
        receive_command(command, strlen(command));
        assert(record_exists && commits == 1);
        switch (fault) {
        case 0: stored_bytes--; break;
        case 1: stored_record.format++; break;
        case 2: stored_record.used = 2; break;
        case 3: stored_record.event_count = OTA_OUTBOX_SIZE + 1; break;
        case 4: memset(stored_record.command, 'X', sizeof(stored_record.command)); break;
        case 5:
            stored_record.event_count = 1;
            memset(stored_record.events[0], 'X', OTA_EVENT_BYTES);
            break;
        }
        assert(!try_reboot() && g_storage_failed && !g_ota && !g_ota_ready);
        assert(commits == 1 && !write_count && !activate_count);
    }
    reset_case();
    receive_command(command, strlen(command));
    fail_allocation = sizeof(stored_record);
    assert(!try_reboot() && !g_ota && !g_storage_failed && commits == 1);
    fail_allocation = 0;
    reboot_ram();
    run_worker();
    assert(strstr(stored_record.terminal_event, "INTERRUPTED") && !write_count);
    puts("PASS: corrupt legacy record preserved and low memory does not overwrite recovery");
}

/** @brief 故障发生在进入升级的边界。只有完成首个检查点才允许 DONE，不能提前写应用槽。 */
static void test_command_completion(const char *command)
{
    reset_case();
    receive_command(command, strlen(command));
    interrupt_at = "\"code\":\"DONE\"";
    remaining_drops = 1;
    offline_ticks = 5;
    execute_install();
    assert(first_send == 1 && interrupted_ticket && generation_id == 13);
    assert(!strcmp(messages[1], messages[2]) && strstr(messages[3], "DOWNLOADING"));
    assert(activate_count == 1 && restart_count == 1);

    // 确认一直不到时耗尽原预算，升级以独立的失败事件结束，不允许擦写。
    reset_case();
    receive_command(command, strlen(command));
    interrupt_at = "\"code\":\"DONE\"";
    remaining_drops = 1;
    offline_ticks = 10000;
    execute_install();
    assert(interrupted_ticket && !write_count && !activate_count && !restart_count);
    expect_terminal("FAILED");

    // 断电发生在进度落盘后、DONE 发出前。恢复只补回执、进度和中断结果，不重做升级。
    reset_case();
    receive_command(command, strlen(command));
    assert(wait_published(g_acceptance, monotonic_ms + 1000));
    g_ota->phase = OTA_DOWNLOADING;
    assert(queue_report("DOWNLOADING", 0, NULL, NULL));
    assert(commits == 2 && publish_count == 1 && strstr(stored_record.accepted_ack, "DONE"));
    reboot_ram();
    run_worker();
    assert(!strcmp(messages[1], stored_record.accepted_ack) && strstr(messages[2], "DOWNLOADING"));
    assert(strstr(messages[3], "INTERRUPTED") && strstr(messages[4], "versionInfo"));
    assert(!write_count && !activate_count && !restart_count);
    puts("PASS: command DONE reconnect, deadline and power-cut recovery");
}

/** @brief 运行实际 OTA、验签与摘要代码的集成回归，替身仅覆盖 SDK 和网络。 */
int main(int argc, char **argv)
{
    assert(argc == 2); char *command = load_command(argv[1], "valid.json");
    test_command_completion(command);
    test_storage_budget(command);
    test_checkpoint_power_cut(command);
    test_idle_record(command);
    test_bad_record(command);
    test_offline_boot(command);
    test_worker_requests(command);
    test_version_does_not_block(command);
    test_adapter(command);
    test_upgrade_and_recovery(command); test_rollback(command); test_phase_reconnect(command); test_failures(command); test_interruption_and_outbox(command);
    test_redelivery_and_budget(command); test_boot_failure(command);
    free(command);
    command = load_command(argv[1], "string-longs.json"); test_upgrade_and_recovery(command);
    free(command);
    // 非手动任务同样经过收单、去重、验签、安装和启动确认，防止只放开预检却无法执行。
    const char *modes[] = {"mode-silent.json", "mode-scheduled.json", "mode-gray.json", "mode-forced.json"};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        command = load_command(argv[1], modes[i]);
        test_upgrade_and_recovery(command);
        free(command);
    }
    puts("PASS: SILENT, SCHEDULED, GRAY and FORCED reach confirmed boot");
    char *downgrade = load_command(argv[1], "downgrade.json");
    test_downgrade_and_recovery(downgrade); test_downgrade_failures(downgrade);
    command = load_command(argv[1], "downgrade-license.json"); test_downgrade_rejection(command); free(command);
    command = load_command(argv[1], "upgrade-both-operations.json"); test_ab_cycles(command, downgrade);
    free(command); free(downgrade); puts("25 OTA runtime integration groups passed"); return 0;
}
