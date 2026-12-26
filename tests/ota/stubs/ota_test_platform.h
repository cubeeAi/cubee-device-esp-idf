#ifndef OTA_TEST_PLATFORM_H
#define OTA_TEST_PLATFORM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NVS_NOT_FOUND 2
#define ESP_ERR_HTTP_EAGAIN 0x7007
#define ESP_RST_POWERON 1
#define ESP_PARTITION_TYPE_APP 0
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_SUBTYPE_DATA_NVS 2
#define ESP_PARTITION_SUBTYPE_ANY 0xff
#define ESP_IMAGE_VERIFY 0
#define NVS_READWRITE 1
#define NVS_READONLY 0
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(value) (value)
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))
typedef int esp_err_t;
typedef int nvs_handle_t;
typedef unsigned esp_ota_handle_t;
typedef unsigned TickType_t;
typedef unsigned UBaseType_t;
typedef int BaseType_t;
typedef struct ota_test_queue *QueueHandle_t;
typedef int *SemaphoreHandle_t;
typedef void *TaskHandle_t;
typedef struct { char version[32]; char date[16]; char time[16]; uint32_t secure_version; } esp_app_desc_t;
typedef struct { char label[20]; uint32_t address; uint32_t size; } esp_partition_t;
typedef struct { uint32_t offset; uint32_t size; } esp_partition_pos_t;
typedef struct { uint32_t image_len; } esp_image_metadata_t;
typedef enum { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID, ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_INVALID } esp_ota_img_states_t;
typedef struct { const char *url; int (*crt_bundle_attach)(void *); int timeout_ms; bool disable_auto_redirect; int buffer_size; } esp_http_client_config_t;
typedef struct ota_test_http *esp_http_client_handle_t;

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle);
esp_err_t nvs_open_from_partition(const char *partition, const char *name, int mode, nvs_handle_t *handle);
esp_err_t nvs_flash_init_partition(const char *partition);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size);
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *value, size_t *size);
esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value);
esp_err_t nvs_commit(nvs_handle_t handle);
void nvs_close(nvs_handle_t handle);
QueueHandle_t xQueueCreate(unsigned capacity, unsigned size);
int xQueueReceive(QueueHandle_t queue, void *value, unsigned timeout);
int xQueueSend(QueueHandle_t queue, const void *value, unsigned timeout);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t lock, unsigned timeout);
int xSemaphoreGive(SemaphoreHandle_t lock);
int xTaskCreate(void (*task)(void *), const char *name, uint32_t stack, void *arg, unsigned priority, TaskHandle_t *handle);
void vTaskDelay(unsigned ticks);
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start);
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *buffer, size_t size);
esp_err_t esp_image_verify(int mode, const esp_partition_pos_t *position, esp_image_metadata_t *metadata);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition, esp_app_desc_t *description);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition, esp_ota_img_states_t *state);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);
esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t size, esp_ota_handle_t *handle);
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *buffer, size_t size);
esp_err_t esp_ota_end(esp_ota_handle_t handle);
esp_err_t esp_ota_abort(esp_ota_handle_t handle);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition);
bool esp_secure_boot_enabled(void);
int esp_reset_reason(void);
void esp_restart(void);
int esp_crt_bundle_attach(void *config);
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int length);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
int esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout);
int esp_http_client_read(esp_http_client_handle_t client, char *buffer, int length);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client);
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);
#endif
