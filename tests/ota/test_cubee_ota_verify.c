#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cubee_ota_verify.h"

/** @brief 从测试目录读取 UTF-8 文件，不对签名清单重新序列化。 */
static char *read_file(const char *directory, const char *name)
{
    char path[1024]; snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "rb"); assert(file != NULL);
    fseek(file, 0, SEEK_END); long size = ftell(file); rewind(file);
    assert(size > 0 && size < 10000);
    char *text = calloc((size_t)size + 1, 1); assert(text != NULL);
    assert(fread(text, 1, (size_t)size, file) == (size_t)size); fclose(file); return text;
}

/** @brief 用真实 mbedTLS 验签，验证大整数、清单绑定与安全拒绝路径。 */
// 测试身份与公钥均为离线夹具，不引入任何产品配置。
static const cubee_ota_config_t *policy(const char *pem)
{
    static cubee_ota_config_t config = {
        .product_key = "TESTPRODUCT", .hardware_model = "TEST-BOARD", .slot_limit = 0x1f0000
    };
    config.public_key_pem = pem;
    return &config;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    char *pem = read_file(argv[1], "public.pem");
    const char *cases[] = {"valid.json", "string-longs.json", "hardware.json", "legacy-hardware.json", "license.json", "dependency.json", "range.json", "digest.json", "handler.json", "http.json", "direction.json", "signature.json", "lowercase-command.json", "lowercase-manifest.json"};
    char *source_sha = read_file(argv[1], "source.sha");
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char *command = read_file(argv[1], cases[i]);
        cubee_ota_plan_t plan = {0}; const char *code = NULL, *message = NULL;
        bool accepted = cubee_ota_verify_command(command, strlen(command), policy(pem), "1.2.0", source_sha, 1790992801, &plan, &code, &message);
        assert(accepted == (i < 2));
        if (accepted) {
            assert(plan.task_id == INT64_MAX && plan.package_id == 9007199254740993LL);
            assert(plan.device_task_id == 9007199254740995LL && plan.file_size == 100000);
            assert(!cubee_ota_verify_command(command, strlen(command), policy(""), "1.2.0", source_sha, 1790992801, &plan, &code, &message));
        } else {
            assert(code != NULL && message != NULL);
            // 产品别名只用于旧出厂配置；OTA 清单不能继续使用旧硬件型号。
            if (strcmp(cases[i], "hardware.json") == 0 || strcmp(cases[i], "legacy-hardware.json") == 0)
                assert(strcmp(code, "HARDWARE_MISMATCH") == 0);
        }
        printf("PASS: signed manifest %s\n", cases[i]); free(command);
    }
    char *target_sha = read_file(argv[1], "target.sha");
    /** @brief 每个拒绝场景明确检查错误分类，防止不支持降级时掩盖签名或许可问题。 */
    const struct { const char *file; const char *from_version; bool accepted; const char *code; } directional_cases[] = {
        {"mode-silent.json", "1.2.0", true, "ACCEPTED"},
        {"mode-scheduled.json", "1.2.0", true, "ACCEPTED"},
        {"mode-gray.json", "1.2.0", true, "ACCEPTED"},
        {"mode-forced.json", "1.2.0", true, "ACCEPTED"},
        {"mode-expired.json", "1.2.0", false, "SAFETY_LIMIT"},
        {"mode-no-deadline.json", "1.2.0", false, "BAD_PAYLOAD"},
        {"mode-unknown.json", "1.2.0", false, "UNSUPPORTED"},
        {"mode-wrong-type.json", "1.2.0", false, "UNSUPPORTED"},
        {"upgrade-both-operations.json", "1.2.0", true, "ACCEPTED"},
        {"downgrade.json", "1.2.1", true, "ACCEPTED"},
        {"downgrade-license.json", "1.2.1", false, "SAFETY_LIMIT"},
        {"upgrade-license.json", "1.2.0", false, "SAFETY_LIMIT"},
        {"downgrade-direction.json", "1.2.0", false, "VERSION_DIRECTION_MISMATCH"},
        {"downgrade-same-version.json", "1.2.1", false, "VERSION_DIRECTION_MISMATCH"},
        {"upgrade-same-version.json", "1.2.0", false, "VERSION_DIRECTION_MISMATCH"},
        {"reinstall.json", "1.2.0", false, "UNSUPPORTED"},
        {"rollback-operation.json", "1.2.1", false, "UNSUPPORTED"},
        {"unknown-operation.json", "1.2.1", false, "UNSUPPORTED"},
        {"downgrade-range.json", "1.2.1", false, "VERSION_DIRECTION_MISMATCH"},
        {"downgrade-digest.json", "1.2.1", false, "BAD_PAYLOAD"},
        {"downgrade-production.json", "1.2.1", false, "SAFETY_LIMIT"},
        {"downgrade-source.json", "1.2.1", false, "VERSION_DIRECTION_MISMATCH"},
        {"downgrade-operations-type.json", "1.2.1", false, "SAFETY_LIMIT"},
        {"downgrade-no-operations.json", "1.2.1", false, "SAFETY_LIMIT"},
        {"downgrade-signature.json", "1.2.1", false, "SAFETY_LIMIT"},
    };
    for (size_t i = 0; i < sizeof(directional_cases) / sizeof(directional_cases[0]); ++i) {
        char *command = read_file(argv[1], directional_cases[i].file);
        cubee_ota_plan_t plan = {0}; const char *code = NULL, *message = NULL;
        const char *current_sha = strcmp(directional_cases[i].from_version, "1.2.0") == 0 ? source_sha : target_sha;
        bool accepted = cubee_ota_verify_command(command, strlen(command), policy(pem), directional_cases[i].from_version,
            current_sha, 1790992801, &plan, &code, &message);
        assert(accepted == directional_cases[i].accepted);
        assert(code && strcmp(code, directional_cases[i].code) == 0 && message);
        if (accepted) assert(plan.operation == (strcmp(directional_cases[i].file, "downgrade.json") == 0 ? CUBEE_OTA_DOWNGRADE : CUBEE_OTA_UPGRADE));
        printf("PASS: direction/authorization %s\n", directional_cases[i].file); free(command);
    }
    // 兼容范围覆盖多个来源，不要求逐个安装中间版本；扩大范围也不能绕过真实来源校验。
    const struct { const char *file; const char *current_version; const char *target_version; bool accepted; } forward_cases[] = {
        {"baseline-patch.json", "1.1.0", "1.1.2", true},
        {"baseline-minor.json", "1.1.0", "1.2.0", true},
        {"intermediate-minor.json", "1.1.1", "1.2.0", true},
        {"baseline-excluded.json", "1.1.0", "1.2.0", false},
        {"older-baseline.json", "1.0.9", "1.2.0", false},
        {"frozen-source-mismatch.json", "1.1.0", "1.2.0", false},
    };
    for (size_t i = 0; i < sizeof(forward_cases) / sizeof(forward_cases[0]); ++i) {
        char *command = read_file(argv[1], forward_cases[i].file);
        cubee_ota_plan_t plan = {0}; const char *code = NULL, *message = NULL;
        bool accepted = cubee_ota_verify_command(command, strlen(command), policy(pem), forward_cases[i].current_version,
            source_sha, 1790992801, &plan, &code, &message);
        assert(accepted == forward_cases[i].accepted);
        assert(code && strcmp(code, accepted ? "ACCEPTED" : "VERSION_DIRECTION_MISMATCH") == 0 && message);
        if (accepted) {
            assert(plan.operation == CUBEE_OTA_UPGRADE);
            assert(strcmp(plan.from_version, forward_cases[i].current_version) == 0);
            assert(strcmp(plan.target_version, forward_cases[i].target_version) == 0);
        }
        printf("PASS: baseline/skip-version compatibility %s\n", forward_cases[i].file); free(command);
    }
    free(target_sha); free(source_sha); free(pem); printf("%zu OTA signature/preflight cases passed\n", sizeof(cases) / sizeof(cases[0]) + sizeof(directional_cases) / sizeof(directional_cases[0]) + sizeof(forward_cases) / sizeof(forward_cases[0])); return 0;
}
