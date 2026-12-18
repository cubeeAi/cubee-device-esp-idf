// SPDX-License-Identifier: Apache-2.0
// 同一驱动分别链接两个版本各自的生产代码与平台替身。两个进程之间仅交换原始
// execution 字节，禁止通过共享结构体或 JSON 转换掩盖二进制布局变化。
#define main ota_runtime_suite
#include <test_cubee_ota_runtime.c>
#undef main

// 只在主机测试目录读写由一次性夹具生成的记录。拒绝短读与尾部额外字节。
static void snapshot(const char *path, bool output)
{
    FILE *file = fopen(path, output ? "wb" : "rb");
    assert(file);
    if (output) {
        assert(record_exists && fwrite(&stored_record, sizeof(stored_record), 1, file) == 1);
    } else {
        assert(fread(&stored_record, sizeof(stored_record), 1, file) == 1);
        assert(fgetc(file) == EOF && !ferror(file));
        record_exists = true;
    }
    assert(!fclose(file));
}

// 写端在刚接单或激活前结束，读端模拟目标启动、回滚、原槽掉电恢复或终态重投。
int main(int argc, char **argv)
{
    assert(argc == 5);
    const char *mode = argv[1];
    char *command = load_command(argv[2], "valid.json");
    reset_case();
    if (!strcmp(mode, "queued") || !strcmp(mode, "install")) {
        receive_command(command, strlen(command));
        assert(stored_record.phase == OTA_QUEUED && !write_count);
        if (!strcmp(mode, "install")) {
            execute_install();
            assert(activate_count == 1 && restart_count == 1 && stored_record.phase == OTA_REBOOTING);
        }
    } else {
        snapshot(argv[3], false);
        assert(stored_record.format == 1 && !strcmp(stored_record.command, command));
        if (!strcmp(mode, "SUCCESS")) {
            active_slot = 1;
            image_states[1] = ESP_OTA_IMG_PENDING_VERIFY;
        } else if (!strcmp(mode, "ROLLED_BACK")) {
            image_states[1] = ESP_OTA_IMG_ABORTED;
        } else if (!strcmp(mode, "replay")) {
            assert(stored_record.phase == OTA_TERMINAL && !stored_record.event_count);
            active_slot = strstr(stored_record.terminal_event, "SUCCESS") ? 1 : 0;
        } else {
            assert(!strcmp(mode, "FAILED") && stored_record.phase == OTA_QUEUED);
        }
        reboot_ram();
        run_worker();
        assert(stored_record.phase == OTA_TERMINAL && !stored_record.event_count);
        if (strcmp(mode, "replay")) assert(strstr(stored_record.terminal_event, mode));
        else assert(!commits);
        assert(publish_count >= 2 && !strcmp(messages[publish_count - 2], stored_record.terminal_event));
        assert(strstr(messages[publish_count - 1], "versionInfo") && cubee_ota_version_report_ready());
        // 跨版本重投仍返回原接受结果，不能因来源或目标版本变化再次安装。
        unsigned before = commits;
        assert(cubee_ota_submit(command, strlen(command)));
        run_worker();
        assert(commits == before && !write_count && !activate_count && !restart_count);
        assert(publish_count >= 3 && !strcmp(messages[publish_count - 3], stored_record.accepted_ack));
        assert(!strcmp(messages[publish_count - 2], stored_record.terminal_event));
    }
    snapshot(argv[4], true);
    free(command);
    return 0;
}
