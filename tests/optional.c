// SPDX-License-Identifier: Apache-2.0
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "cubee_net_diag.h"
#include "form.h"

// 只记录已正常上线后的中断，重连期间重复故障不能改变初始掉线时间。
static void diagnostics(void)
{
    cubee_net_diag_t d = {0};
    cubee_net_report_t r;
    cubee_net_diag_lost(&d, 10, CUBEE_NET_LOSS_WIFI, 1);
    assert(cubee_net_diag_ready(&d, 20) && !d.count);
    cubee_net_diag_error(&d, 100, 1, 32, -7, 3);
    cubee_net_diag_lost(&d, 110, CUBEE_NET_LOSS_MQTT, 0);
    cubee_net_diag_lost(&d, 230, CUBEE_NET_LOSS_WIFI, 201);
    assert(cubee_net_diag_ready(&d, 300));
    assert(!cubee_net_diag_peek(&d, 310, 0, &r));
    assert(cubee_net_diag_peek(&d, 310, 1780000000123LL, &r));
    assert(r.offline_ms == 190 && r.wifi_reason == 201 && r.socket_errno == 32);
    assert(r.cause == CUBEE_NET_LOSS_MQTT && r.sequence == 1);
    char first[512], retry[512];
    assert(!cubee_net_diag_json(&r, 7, first, 5));
    assert(cubee_net_diag_json(&r, 7, first, sizeof(first)));
    cubee_net_diag_sent(&d, 2);
    assert(!cubee_net_diag_peek(&d, 2309, 1780000002122LL, &r));
    assert(cubee_net_diag_peek(&d, 2310, 1780000002123LL, &r));
    assert(cubee_net_diag_json(&r, 7, retry, sizeof(retry)) && !strcmp(first, retry));
    cubee_net_diag_error(&d, 2400, 1, 9, 7, 0);
    cubee_net_diag_lost(&d, 5000, CUBEE_NET_LOSS_IP, 0);
    assert(cubee_net_diag_ready(&d, 5010) && d.count == 2);
    cubee_net_diag_lost(&d, 5020, CUBEE_NET_LOSS_STOP, 0);
    assert(!cubee_net_diag_ready(&d, 5030) && d.count == 2);
    cubee_net_diag_sent(&d, 1);
    assert(cubee_net_diag_peek(&d, 5040, 1780000005123LL, &r));
    assert(r.sequence == 2 && !r.mqtt_error && r.offline_ms == 10);
    cubee_net_diag_sent(&d, 2);
    assert(!d.count);
}

// 验证表单只接受两个有界字段，百分号编码按解码后的字节数判断。
static void credentials(void)
{
    cubee_credentials_t c;
    const char *valid = "pass=01234567%26%25&ssid=%E5%AE%B6+%2B";
    assert(cubee_parse_credentials(valid, strlen(valid), &c));
    assert(!strcmp(c.ssid, "家 +") && !strcmp(c.pass, "01234567&%"));
    const char *open = "ssid=Guest&pass=";
    assert(cubee_parse_credentials(open, strlen(open), &c) && !*c.pass);
    const char *invalid[] = {
        "", "ssid=&pass=", "ssid=x", "pass=a", "ssid=a&ssid=b&pass=", "ssid=x&pass=short",
        "ssid=%00&pass=", "ssid=%2g&pass=", "ssid=x&pass=%", "ssid=x&pass=&", "ssid=x&pass=&x=1",
        "ssid=012345678901234567890123456789012&pass=", "ssid=123&pass=1234567%0A"
    };
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        assert(!cubee_parse_credentials(invalid[i], strlen(invalid[i]), &c));
    char max[128];
    int n = snprintf(max, sizeof(max), "ssid=%032d&pass=%064d", 0, 1);
    assert(cubee_parse_credentials(max, n, &c) && strlen(c.ssid) == 32 && strlen(c.pass) == 64);
    max[n - 1] = 'Z';
    assert(!cubee_parse_credentials(max, n, &c));
}

// 两台手机同时提交时，只有取得试连窗口的页面可以将保存结果归为自己的成功。
static void trial_ownership(void)
{
    const char *a = "0123456789abcdef0123456789abcdef";
    const char *b = "ffffffffffffffffffffffffffffffff";
    assert(cubee_trial_id_valid(a) && cubee_trial_id_valid(b));
    assert(!cubee_trial_id_valid(NULL) && !cubee_trial_id_valid("") && !cubee_trial_id_valid(a + 1));
    assert(!cubee_trial_id_valid("0123456789abcdef0123456789abcdeg"));
    assert(!strcmp(cubee_trial_status("connecting", a, b), "other_busy"));
    assert(!strcmp(cubee_trial_status("saved", a, b), "other_saved"));
    assert(!strcmp(cubee_trial_status("saved", a, NULL), "other_saved"));
    assert(!strcmp(cubee_trial_status("saved", a, a), "saved"));
    assert(!strcmp(cubee_trial_status("failed", a, b), "idle"));
    assert(!strcmp(cubee_trial_status("save_failed", a, a), "save_failed"));
    assert(!strcmp(cubee_trial_status("closed", a, b), "closed"));
}

int main(void)
{
    diagnostics();
    credentials();
    trial_ownership();
    puts("PASS network diagnostics and provisioning form");
}
