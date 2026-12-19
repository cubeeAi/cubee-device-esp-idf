#include "cubee_log_store.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static cubee_log_store_t store;
static cubee_log_t log_queue;
static char packet[CUBEE_LOG_BYTES + 1];
static const cubee_log_config_t start = {true, CUBEE_LOG_SYSTEM, 1800000000};
static const cubee_log_config_t stop = {false, CUBEE_LOG_SYSTEM, 1800000000};

/** 模拟设备重启，保留真实 Flash 替身中的数据，不继承任何 RAM 游标。 */
static void reboot(size_t budget)
{
    assert(cubee_log_store_open(&store, "unit", budget));
    cubee_log_restore(&store, &log_queue);
}

/** 新协议只有两个字段，不能自动忽略旧字段、未知类别或重复的类别。 */
static void test_protocol(void)
{
    assert(sizeof(log_queue) <= 8192);
    cubee_log_config_t cfg;
    cJSON *cmd = cJSON_Parse("{\"type\":\"writeProperty\",\"ts\":1800000000,\"payload\":{"
        "\"identifier\":\"diagnosticLogging\",\"value\":{\"enabled\":true,\"categories\":[\"system\"]}}}");
    assert(!cubee_log_parse(cmd, CUBEE_LOG_NETWORK, &cfg));
    assert(cubee_log_parse(cmd, CUBEE_LOG_SYSTEM, &cfg));
    cJSON *v = cJSON_GetObjectItem(cJSON_GetObjectItem(cmd,"payload"),"value");
    cJSON_AddNumberToObject(v,"durationSec",60);
    assert(!cubee_log_parse(cmd, CUBEE_LOG_SYSTEM, &cfg));
    cJSON_DeleteItemFromObject(v,"durationSec");
    cJSON_AddItemToArray(cJSON_GetObjectItem(v,"categories"),cJSON_CreateString("system"));
    assert(!cubee_log_parse(cmd,CUBEE_LOG_SYSTEM,&cfg));
    cJSON_Delete(cmd);

    test_flash_reset();
    assert(!cubee_log_store_open(&store,"unit",16383));
    reboot(65536);
    assert(!log_queue.config.enabled);
    assert(cubee_log_apply(&store,&start,"start") == CUBEE_LOG_APPLIED);
    reboot(65536);
    assert(cubee_log_apply(&store,&start,"start") == CUBEE_LOG_DUPLICATE);
    assert(log_queue.config.enabled && !strcmp(log_queue.session,"start"));
    cJSON *root = cJSON_CreateObject();
    assert(cubee_log_report(&log_queue,root,3));
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(root,"diagnosticLogging")) == 2);
    cJSON_Delete(root);
}

/** 写入受控模板并立即模拟一次离线归档，使用固件相同的出队条件。 */
static void archive(const char *boot, int64_t now, const char *msg)
{
    cubee_log_write(&log_queue,now,0,CUBEE_LOG_SYSTEM,CUBEE_LOG_WARN,"test",msg);
    assert(log_queue.count == 1);
    cubee_log_offline(&log_queue);
    const cubee_log_line_t *line = cubee_log_pin_offline(&log_queue);
    assert(line && !cubee_log_pin_offline(&log_queue));
    int lost = cubee_log_archive(&store,boot,line,log_queue.dropped);
    assert(lost >= 0);
    log_queue.dropped += (unsigned)lost;
    cubee_log_finish(&log_queue,true);
}

/** 同时覆盖超长 UTF-8、时间跨天、队列淘汰和发送中追加。 */
static void test_queue(void)
{
    char msg[1600] = "";
    for (int i=0; i<100; ++i) strcat(msg, "中文\n\"\\");
    cubee_log_write(&log_queue,0,0,CUBEE_LOG_NETWORK,CUBEE_LOG_WARN,"wifi","filtered");
    assert(!log_queue.count);
    cubee_log_write(&log_queue,0,0,CUBEE_LOG_SYSTEM,CUBEE_LOG_ERROR,"test",msg);
    assert(!cubee_log_peek(&log_queue,"boot",499,packet));
    assert(cubee_log_peek(&log_queue,"boot",500,packet) == 1);
    assert(strstr(packet,"\"truncated\":true"));
    cubee_log_finish(&log_queue,false);
    for (int i=0;i<19;++i) cubee_log_write(&log_queue,505,0,CUBEE_LOG_SYSTEM,CUBEE_LOG_INFO,"test",msg);
    assert(log_queue.dropped == 6 && !cubee_log_peek(&log_queue,"boot",506,packet));
    unsigned lines = cubee_log_peek(&log_queue,"boot",86400000,packet);
    assert(lines && lines<8 && strlen(packet)<=2048);
    cJSON *body = cJSON_Parse(packet);
    assert(body && (unsigned)cJSON_GetArraySize(cJSON_GetObjectItem(body,"lines"))==lines);
    cJSON_Delete(body);
    cubee_log_offline(&log_queue);
    cubee_log_finish(&log_queue,true);
    assert(log_queue.offline == 14-lines);

    // 使用最小预算强制多轮覆盖，重启后计数和原始标识必须保持。
    test_flash_reset();
    reboot(16384);
    assert(cubee_log_apply(&store,&start,"bounded")==CUBEE_LOG_APPLIED);
    reboot(16384);
    for (int i=0;i<160;++i) archive("boot1",i,msg);
    assert(store.state.end-store.state.first==1 && log_queue.dropped>100);
    unsigned dropped=log_queue.dropped;
    reboot(16384);
    assert(log_queue.dropped==dropped);
    int n;
    unsigned total=0;
    while ((n=cubee_log_replay(&store,dropped,packet))>0) {
        body=cJSON_Parse(packet);
        assert(body && strstr(packet,"补发 原启动后") && strstr(packet,"boot1") && strlen(packet)<=2048);
        cJSON *rows=cJSON_GetObjectItem(body,"lines");
        for(int j=0;j<n;++j) {
            cJSON *row=cJSON_GetArrayItem(rows,j);
            char *json=cJSON_PrintUnformatted(row);
            assert(strlen(json)<=512 && cJSON_GetObjectItem(row,"seq")->valueint==(int)++total+(int)dropped);
            cJSON_free(json);
        }
        cJSON_Delete(body);
        assert(cubee_log_advance(&store,dropped));
    }
    assert(!n && total+dropped==160);
}

/** 命令、正文与游标提交前的断电不能让旧命令复活或丢失已提交记录。 */
static void test_recovery(void)
{
    test_flash_reset();
    reboot(65536);
    assert(cubee_log_apply(&store,&start,"one")==CUBEE_LOG_APPLIED);
    reboot(65536);
    archive("b1",42,"before reset");
    cubee_log_write(&log_queue,43,0,CUBEE_LOG_SYSTEM,CUBEE_LOG_ERROR,"wifi","partial");
    test_flash_writes_left=1;
    assert(cubee_log_archive(&store,"b1",&log_queue.lines[0],0)<0);
    test_flash_writes_left=-1;
    reboot(65536);
    archive("b2",7,"after reset");
    assert(cubee_log_replay(&store,0,packet)==1 && strstr(packet,"b1") && !strstr(packet,"partial"));
    char retry[sizeof(packet)];
    strcpy(retry,packet);
    assert(cubee_log_replay(&store,0,packet)==1 && !strcmp(retry,packet));
    assert(cubee_log_advance(&store,0));
    assert(cubee_log_replay(&store,0,packet)==-2 && cubee_log_skip_corrupt(&store,0));
    assert(cubee_log_replay(&store,1,packet)==1 && strstr(packet,"b2"));
    test_flash_writes_left=1;
    assert(cubee_log_apply(&store,&stop,"close")==CUBEE_LOG_IO_ERROR);
    test_flash_writes_left=-1;
    reboot(65536);
    assert(log_queue.config.enabled && cubee_log_replay(&store,1,packet)==1);
    assert(cubee_log_apply(&store,&stop,"close")==CUBEE_LOG_APPLIED);
    reboot(65536);
    assert(!log_queue.config.enabled && cubee_log_apply(&store,&start,"one")==CUBEE_LOG_DUPLICATE);
    assert(!store.state.enabled && !cubee_log_replay(&store,0,packet));
    assert(cubee_log_apply(&store,&start,"two")==CUBEE_LOG_APPLIED);
    reboot(65536);
    archive("b3",8,"new");
    assert(cubee_log_store_open(&store,"different-device",65536));
    assert(!store.state.enabled && !cubee_log_replay(&store,0,packet));
}

/** 最小分区只有一个可见数据块，覆盖时每个写入边界都可能掉电。 */
static void test_interrupted_rollover(void)
{
    for (int cut = 0; cut <= 6; ++cut) {
        test_flash_reset();
        reboot(16384);
        assert(cubee_log_apply(&store, &start, "roll") == CUBEE_LOG_APPLIED);
        reboot(16384);
        archive("old", 1, "committed");
        reboot(16384);
        cubee_log_write(&log_queue, 2, 0, CUBEE_LOG_SYSTEM, CUBEE_LOG_WARN, "boot", "replacement");
        test_flash_writes_left = cut;
        int lost = cubee_log_archive(&store, "new", &log_queue.lines[0], 0);
        test_flash_writes_left = -1;
        reboot(16384);
        assert(cubee_log_replay(&store, log_queue.dropped, packet) == 1);
        if (cut == 6) {
            assert(lost == 1 && log_queue.dropped == 1 && strstr(packet, "replacement"));
        } else {
            assert(lost < 0 && !log_queue.dropped && strstr(packet, "committed"));
        }
        // 游标提交失败的记录必须仍可由重启后的同一会话读出。
        test_flash_writes_left = 1;
        assert(!cubee_log_advance(&store, log_queue.dropped));
        test_flash_writes_left = -1;
        reboot(16384);
        assert(cubee_log_replay(&store, log_queue.dropped, packet) == 1);
        assert(cubee_log_advance(&store, log_queue.dropped));
        reboot(16384);
        assert(!cubee_log_replay(&store, log_queue.dropped, packet));
    }
}

int main(void)
{
    test_protocol();
    test_queue();
    test_recovery();
    test_interrupted_rollover();
    puts("PASS: persistent log switch, bounded rollover, UTF-8, power loss and replay");
}
