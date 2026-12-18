#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cubee_ota_protocol.h"

/** @brief 验证任务整数经过解析和重新序列化后仍保留全部 64 位精度。 */
static void test_exact_json(void)
{
    const char *text = "{\"taskId\":9223372036854775807,\"modules\":[{\"packageId\":9007199254740993}],\"schemaVersion\":1}";
    assert(cubee_ota_json_is_bounded(text, strlen(text)));
    cJSON *root = cubee_ota_json_parse(text, strlen(text));
    assert(root != NULL);
    int64_t id = 0;
    assert(cubee_ota_json_integer(root, "taskId", 1, INT64_MAX, &id));
    assert(id == INT64_MAX);
    cJSON *module = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "modules"), 0);
    assert(cubee_ota_json_integer(module, "packageId", 1, INT64_MAX, &id));
    assert(id == 9007199254740993LL);
    char *serialized = cJSON_PrintUnformatted(root);
    assert(strstr(serialized, "9223372036854775807") != NULL);
    assert(strstr(serialized, "9007199254740993") != NULL);
    cJSON_free(serialized); cJSON_Delete(root);
    const char *invalid[] = {
        "{\"id\":1,\"id\":2}", "{\"id\":01}", "{\"id\":1} garbage", "{\"id\":\"a\\u0000b\"}"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        assert(cubee_ota_json_parse(invalid[i], strlen(invalid[i])) == NULL);
    const char *deep = "[[[[[[[[[[[[[[[[[0]]]]]]]]]]]]]]]]]";
    assert(!cubee_ota_json_is_bounded(deep, strlen(deep)));
    assert(cubee_ota_json_parse(deep, strlen(deep)) == NULL);
    const char *string_ids = "{\"id\":\"9223372036854775807\"}";
    root = cubee_ota_json_parse(string_ids, strlen(string_ids));
    assert(root && cubee_ota_json_integer(root, "id", 1, INT64_MAX, &id) && id == INT64_MAX);
    cJSON_Delete(root);
    const char *non_integer[] = {"{\"id\":1.0}", "{\"id\":1e3}", "{\"id\":9223372036854775808}", "{\"id\":\"01\"}",
        "{\"id\":\"+1\"}", "{\"id\":\"1e3\"}", "{\"id\":\"9223372036854775808\"}", "{\"id\":\" 1\"}"};
    for (size_t i = 0; i < sizeof(non_integer) / sizeof(non_integer[0]); ++i) {
        root = cubee_ota_json_parse(non_integer[i], strlen(non_integer[i]));
        assert(root != NULL && !cubee_ota_json_integer(root, "id", 1, INT64_MAX, &id));
        cJSON_Delete(root);
    }
    puts("PASS: lossless integer JSON and ambiguous input rejection");
}

/** @brief 验证 SemVer 顺序、预发布版本和平台支持的交集范围，禁止宽松解释未知语法。 */
static void test_semver(void)
{
    int comparison = 0;
    assert(cubee_ota_version_compare("1.2.0", "1.1.99", &comparison) && comparison > 0);
    assert(cubee_ota_version_compare("1.2.0-alpha.2", "1.2.0-alpha.10", &comparison) && comparison < 0);
    assert(cubee_ota_version_compare("1.2.0-rc.1", "1.2.0", &comparison) && comparison < 0);
    assert(cubee_ota_version_compare("1.2.0+build-a", "1.2.0+build-b", &comparison) && comparison == 0);
    assert(!cubee_ota_version_compare("01.2.0", "1.2.0", &comparison));
    assert(!cubee_ota_version_compare("1.2", "1.2.0", &comparison));
    assert(!cubee_ota_version_compare("1.2.0-01", "1.2.0", &comparison));
    assert(cubee_ota_version_in_range("1.2.0", ">=1.0.0, <2.0.0"));
    assert(cubee_ota_version_in_range("1.2.0", "=1.2.0"));
    assert(!cubee_ota_version_in_range("2.0.0", ">=1.0.0 <2.0.0"));
    assert(!cubee_ota_version_in_range("1.2.0", "^1.0.0"));
    assert(!cubee_ota_version_in_range("1.2.0", "1.0.0 || 1.2.0"));
    puts("PASS: strict SemVer direction and compatibleFrom ranges");
}

/** @brief 运行便携 OTA 协议回归；任何断言失败均返回非零退出码。 */
int main(void)
{
    test_exact_json(); test_semver();
    puts("2 OTA protocol regression groups passed");
    return 0;
}
