// SPDX-License-Identifier: Apache-2.0
// 使用真实组件和 IDF 的 cJSON，只替换时钟、传输、产品动作和通知。
#include "cubee_device.h"
#include <atomic>
#include <cassert>
#include <climits>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {
const std::string cmd = "cubee/test/cmd";
const std::string resp = "cubee/test/resp";

std::string wire(const std::string &id, const std::string &extra = "",
                 const std::string &type = "set", const std::string &ts = "42")
{
    return "{\"schemaVersion\":1,\"type\":\"" + type + "\",\"ts\":" + ts +
           ",\"reqId\":\"" + id + "\"" + extra + "}";
}

// fixture 仅由一条模拟 MQTT 接收线程驱动。paused 让测试能卡在精确的交接点，
// 不用固定睡眠猜测调度延迟；执行动作计数用来判断重投是否导致重复执行。
struct Fixture {
    cubee_device_t *d = nullptr;
    uint64_t session = 0, now = 91000, handle = 0;
    unsigned actions = 0, changes = 0, wakes = 0, handoffs = 0;
    uint64_t expected_intent = 0;
    bool fail = false, confirm = true, async = false;
    std::atomic<bool> pause{false}, entered{false};
    std::vector<std::string> sent;
    std::vector<uint64_t> tickets;

    static uint64_t clock(void *ctx) { return ++static_cast<Fixture *>(ctx)->now; }

    // 模拟 outbox 满、并发发送和快速 PUBACK。调用状态查询可检出持锁调用回调。
    static bool send(void *ctx, uint64_t session, const char *topic,
                     const char *json, size_t len, uint64_t ticket)
    {
        auto &f = *static_cast<Fixture *>(ctx);
        assert(f.session == session && !std::strcmp(topic, "cubee/test/cmd/ack"));
        assert(len == std::strlen(json));
        (void)cubee_device_ready(f.d);
        f.sent.emplace_back(json, len);
        f.tickets.push_back(ticket);
        f.entered = true;
        while (f.pause) std::this_thread::yield();
        if (f.fail) return false;
        if (f.confirm && ticket) assert(cubee_device_puback(f.d, ticket) == CUBEE_OK);
        return true;
    }

    static cubee_result_t validate(void *ctx, const cubee_message_t *m)
    {
        assert(m->intent == static_cast<Fixture *>(ctx)->expected_intent);
        return cJSON_GetObjectItemCaseSensitive(m->payload, "bad") ? CUBEE_BAD_PAYLOAD : CUBEE_DONE;
    }

    static cubee_result_t execute(void *ctx, uint64_t handle, const cubee_message_t *m)
    {
        auto &f = *static_cast<Fixture *>(ctx);
        assert(!std::strcmp(m->type, "set") && std::strlen(m->wire) == m->size);
        assert(m->intent == f.expected_intent);
        ++f.actions;
        f.handle = handle;
        return f.async ? CUBEE_DEFERRED : CUBEE_DONE;
    }

    static bool handoff(void *ctx, const cubee_message_t *m)
    {
        // 专项流程可读取未经过 double 舍入的数字。
        assert(std::strstr(m->wire, "9223372036854775807"));
        ++static_cast<Fixture *>(ctx)->handoffs;
        return true;
    }

    static void changed(void *ctx, const char *)
    {
        auto &f = *static_cast<Fixture *>(ctx);
        assert(f.sent.back().find("\"DONE\"") != std::string::npos);
        ++f.changes;
    }

    explicit Fixture(bool ready = true, cubee_intent_fn intent = nullptr)
    {
        cubee_config_t cfg{"test", this, send, clock,
            [](void *ctx) { ++static_cast<Fixture *>(ctx)->wakes; }, changed, handoff};
        assert(cubee_device_create(&cfg, &d) == CUBEE_OK);
        const cubee_route_t normal{"set", this, validate, execute, nullptr};
        const cubee_route_t special{"persist", this, nullptr, nullptr, handoff};
        if (intent) {
            assert(cubee_device_register_command_with_intent(d, &normal, intent) == CUBEE_OK);
            assert(cubee_device_register_command_with_intent(d, &special, intent) == CUBEE_INVALID);
        } else {
            assert(cubee_device_register_command(d, &normal) == CUBEE_OK);
        }
        assert(cubee_device_register_command(d, &normal) == CUBEE_INVALID);
        assert(cubee_device_register_command(d, &special) == CUBEE_OK);
        assert(!cubee_device_begin(d));
        assert(cubee_device_wifi(d, CUBEE_WIFI_STARTED) == CUBEE_OK);
        assert(cubee_device_wifi(d, CUBEE_WIFI_ASSOCIATED) == CUBEE_OK);
        assert(cubee_device_wifi(d, CUBEE_WIFI_GOT_IP) == CUBEE_OK);
        session = cubee_device_begin(d);
        assert(session && !cubee_device_begin(d));
        assert(cubee_device_connected(d, session, 11, 12) == CUBEE_OK);
        assert(cubee_device_suback(d, session, 11, 1) == CUBEE_AGAIN);
        if (ready) grant();
        assert(cubee_device_recover(d, 1, 0, false).action == CUBEE_IDLE);
    }

    ~Fixture() { assert(cubee_device_destroy(d) == CUBEE_OK); }

    void grant()
    {
        assert(cubee_device_suback(d, session, 12, 1) == CUBEE_OK);
        assert(cubee_device_ready(d));
    }

    cubee_status_t input(const std::string &data, const std::string &topic = cmd,
                         int offset = 0, int total = 0)
    {
        const int n = static_cast<int>(data.size());
        const cubee_fragment_t f{topic.data(), int(topic.size()), data.data(), n, offset, total ? total : n};
        return cubee_device_receive(d, session, &f);
    }

    // 离线事件和重连由注入时钟推进。旧确认和旧 DISCONNECTED 都不能打开/关闭新会话。
    void reconnect()
    {
        auto old = session;
        assert(cubee_device_disconnected(d, old) == CUBEE_OK);
        assert(cubee_device_recover(d, 50, 0, false).action == CUBEE_IDLE);
        assert(cubee_device_recover(d, 1049, 0, false).action == CUBEE_IDLE);
        auto action = cubee_device_recover(d, 1050, 0, false);
        assert(action.action == CUBEE_RECONNECT_MQTT && action.session != old);
        session = action.session;
        assert(cubee_device_disconnected(d, old) == CUBEE_STALE);
        assert(cubee_device_connected(d, session, 11, 12) == CUBEE_OK);
        assert(cubee_device_suback(d, old, 12, 1) == CUBEE_STALE);
        assert(cubee_device_suback(d, session, 11, 1) == CUBEE_AGAIN);
        grant();
    }
};

// 先收到命令，再收到第二个 SUBACK。接单应当及时，但硬件不能提前动作。
// 已完成的重复请求只需使用已缓存的原始回执，不执行第二次，也不再次发送遥测。
void fragmented()
{
    Fixture f(false);
    auto m = wire("frag", ",\"payload\":{}", "set", "\"42\"");
    assert(f.input(m.substr(0, 13), cmd, 0, m.size()) == CUBEE_INCOMPLETE);
    assert(f.input(m.substr(13), "", 13, m.size()) == CUBEE_OK);
    assert(f.sent.size() == 1 && f.sent[0].find("ACCEPTED") != std::string::npos);
    assert(cubee_device_poll(f.d) == CUBEE_AGAIN && !f.actions && !f.wakes);
    f.grant();
    assert(f.wakes == 1);
    assert(f.input(m) == CUBEE_REPLAY && f.sent[0] == f.sent[1]);
    assert(cubee_device_poll(f.d) == CUBEE_OK);
    assert(f.input(m) == CUBEE_REPLAY && f.sent[2] == f.sent[3]);
    assert(f.actions == 1 && f.changes == 1);
    assert(f.input("a", cmd, 0, 2) == CUBEE_INCOMPLETE);
    f.reconnect();
    assert(f.input("b", "", 1, 2) == CUBEE_INVALID);
    assert(f.input(m) == CUBEE_REPLAY && f.sent.back() == f.sent[2]);
}

// 只有完整且身份可信的包才可以发出拒绝回执。
void invalid()
{
    Fixture f;
    auto m = wire("id");
    assert(f.input(m, "cubee/other/cmd") == CUBEE_INVALID);
    assert(f.input("a", cmd, 0, 2) == CUBEE_INCOMPLETE);
    assert(f.input("b", resp, 1, 2) == CUBEE_INVALID);
    assert(f.input("a", cmd, 0, 4) == CUBEE_INCOMPLETE);
    assert(f.input("b", "", 2, 4) == CUBEE_INVALID);
    assert(f.input("z", cmd, INT_MAX, INT_MAX) == CUBEE_INVALID);
    assert(f.input("z", cmd, -1, 2) == CUBEE_INVALID);
    assert(f.input(std::string(8193, 'x')) == CUBEE_INVALID);
    assert(f.input(m + "x") == CUBEE_INVALID);
    assert(f.input(m + '\0') == CUBEE_INVALID);
    assert(f.input(wire("bad\\u0000")) == CUBEE_INVALID);
    assert(f.input(wire(std::string(129, 'a'))) == CUBEE_INVALID);
    assert(f.input(wire("x", ",\"req\\u0049d\":\"y\"")) == CUBEE_INVALID);
    assert(f.input(wire("x", ",\"n\":01")) == CUBEE_INVALID);
    assert(f.input(wire("x", ",\"n\":1e999")) == CUBEE_INVALID);
    assert(f.input(wire("x", ",\"n\":" + std::string(16, '[') + std::string(16, ']'))) == CUBEE_INVALID);
    assert(f.sent.empty());
    assert(f.input(wire("b", ",\"payload\":[]")) == CUBEE_REJECTED);
    assert(f.input(wire("b", ",\"payload\":{\"bad\":true}")) == CUBEE_REJECTED);
    assert(f.input(wire("b", "", "set", "1.2")) == CUBEE_REJECTED);
    assert(f.input(wire("b", "", "unknown")) == CUBEE_REJECTED);
    assert(f.sent.back().find("UNSUPPORTED_TYPE") != std::string::npos);
    assert(f.input(wire("special", ",\"n\":9223372036854775807", "persist")) == CUBEE_OK);
    assert(f.input(wire("resp", ",\"n\":9223372036854775807"), resp) == CUBEE_OK);
    assert(f.handoffs == 2 && !f.actions && f.sent.size() == 4);
    // 普通缓存和专项任务分别拥有回执，相同 reqId 不能跨路由重放。
    Fixture isolated;
    assert(isolated.input(wire("shared")) == CUBEE_OK);
    assert(isolated.input(wire("shared", ",\"n\":9223372036854775807", "persist")) == CUBEE_OK);
    assert(isolated.handoffs == 1 && isolated.sent.size() == 1);
    assert(cubee_device_poll(isolated.d) == CUBEE_OK);
    assert(f.input(m + std::string(8192 - m.size(), ' ')) == CUBEE_OK);
    assert(cubee_device_poll(f.d) == CUBEE_OK);
}

// 首次接单失败必须取消预留。最终回执失败却必须保留结果与原始时间。
void failures()
{
    Fixture f;
    f.fail = true;
    for (int i = 0; i < 6; ++i) assert(f.input(wire("same")) == CUBEE_SEND_FAILED);
    assert(cubee_device_poll(f.d) == CUBEE_AGAIN && !f.actions);
    f.fail = false;
    assert(f.input(wire("same")) == CUBEE_OK);
    f.fail = true;
    assert(cubee_device_poll(f.d) == CUBEE_SEND_FAILED);
    const auto pending = f.sent.back();
    assert(!f.changes && f.actions == 1);
    f.fail = false;
    assert(cubee_device_poll(f.d) == CUBEE_OK);
    assert(f.sent.back() == pending && f.changes == 1 && f.actions == 1);
    assert(cubee_device_poll(f.d) == CUBEE_AGAIN);
}

// 模拟真正异步执行、完成回调迟到和客户端重建导致 outbox 丢失。
void asynchronous()
{
    Fixture f;
    f.async = true;
    f.confirm = false;
    assert(f.input(wire("work")) == CUBEE_OK);
    assert(cubee_device_poll(f.d) == CUBEE_OK && f.actions == 1);
    assert(cubee_device_destroy(f.d) == CUBEE_FULL);
    assert(f.input(wire("work")) == CUBEE_REPLAY && f.sent[0] == f.sent[1]);
    assert(cubee_device_complete(f.d, f.handle, CUBEE_DONE) == CUBEE_OK);
    assert(cubee_device_complete(f.d, f.handle, CUBEE_DONE) == CUBEE_STALE);
    cubee_device_outbox_lost(f.d);
    assert(cubee_device_puback(f.d, f.tickets[2]) == CUBEE_STALE);
    f.reconnect();
    f.confirm = true;
    assert(cubee_device_poll(f.d) == CUBEE_OK && f.sent[3] == f.sent[0]);
    assert(cubee_device_poll(f.d) == CUBEE_OK && f.sent[4] == f.sent[2]);
    assert(f.changes == 1 && f.actions == 1);
}

// 重发 ACCEPTED 的发送权与异步完成交错时，最后释放发送权的一方必须唤醒 worker。
// 暂停发送回调固定交错顺序，不用睡眠或计时阈值推测结果。
void completion_during_replay()
{
    for (bool fail_replay : {false, true}) {
        Fixture f;
        f.async = true;
        assert(f.input(wire("work")) == CUBEE_OK);
        assert(cubee_device_poll(f.d) == CUBEE_OK);
        const auto wakes = f.wakes;
        f.entered = false;
        f.pause = true;
        f.fail = fail_replay;
        std::thread replay([&] {
            assert(f.input(wire("work")) == (fail_replay ? CUBEE_SEND_FAILED : CUBEE_REPLAY));
        });
        while (!f.entered) std::this_thread::yield();
        assert(cubee_device_complete(f.d, f.handle, CUBEE_DONE) == CUBEE_SEND_FAILED);
        assert(cubee_device_poll(f.d) == CUBEE_AGAIN);
        f.pause = false;
        replay.join();
        assert(f.wakes == wakes + 1 && !f.changes);
        f.fail = false;
        assert(cubee_device_poll(f.d) == CUBEE_OK);
        assert(f.sent.size() == 3 && f.sent[0] == f.sent[1] && f.changes == 1 && f.actions == 1);
        assert(cubee_device_poll(f.d) == CUBEE_AGAIN);
        assert(f.input(wire("work")) == CUBEE_REPLAY && f.wakes == wakes + 1);
    }
}

// 前四个任务占满在途预算。完成后可再接单，但未获传输确认的记录不能被淘汰。
void capacity()
{
    Fixture f;
    f.confirm = false;
    for (int i = 0; i < 4; ++i) assert(f.input(wire(std::to_string(i))) == CUBEE_OK);
    assert(f.input(wire("4")) == CUBEE_FULL);
    for (int i = 0; i < 4; ++i) assert(cubee_device_poll(f.d) == CUBEE_OK);
    for (int i = 4; i < 12; ++i) {
        assert(f.input(wire(std::to_string(i))) == CUBEE_OK);
        assert(cubee_device_poll(f.d) == CUBEE_OK);
    }
    assert(f.input(wire("12")) == CUBEE_FULL);
    assert(f.input(wire("0")) == CUBEE_REPLAY && f.actions == 12);
    for (auto ticket : f.tickets)
        if (ticket) assert(cubee_device_puback(f.d, ticket) == CUBEE_OK);
    f.confirm = true;
    assert(f.input(wire("12")) == CUBEE_OK);
    assert(f.input(wire("1")) == CUBEE_REPLAY);
    assert(cubee_device_poll(f.d) == CUBEE_OK);
    assert(f.input(wire("0")) == CUBEE_OK);
    assert(cubee_device_poll(f.d) == CUBEE_OK && f.actions == 14);
}

// 阻塞在 enqueue 返回之前，验证预留既不能被提前执行，也不能向重投返回假接单。
void concurrent()
{
    Fixture f;
    const auto initial_wakes = f.wakes; // 双订阅完成本身也会唤醒一次。
    f.pause = true;
    std::thread producer([&] { assert(f.input(wire("p")) == CUBEE_OK); });
    while (!f.entered) std::this_thread::yield();
    assert(f.input(wire("p")) == CUBEE_AGAIN);
    assert(cubee_device_poll(f.d) == CUBEE_AGAIN && !f.actions);
    f.pause = false;
    producer.join();
    assert(cubee_device_poll(f.d) == CUBEE_OK && f.actions == 1);
    assert(f.sent.size() == 2 && f.wakes == initial_wakes + 1);
}

// 满缓存时发送失败不算新接单，最早的已完成结果仍要可重放。
void failed_eviction()
{
    Fixture f;
    for (int i = 0; i < CUBEE_RECORDS; ++i) {
        assert(f.input(wire(std::to_string(i))) == CUBEE_OK);
        assert(cubee_device_poll(f.d) == CUBEE_OK);
    }
    f.fail = true;
    assert(f.input(wire("new")) == CUBEE_SEND_FAILED);
    f.fail = false;
    assert(f.input(wire("0")) == CUBEE_REPLAY);
    assert(cubee_device_poll(f.d) == CUBEE_AGAIN && f.actions == CUBEE_RECORDS);
}

// 关闭自动重连的应用必须能处理首次尝试尚未连上就失去 IP 的情况。
// 未完成的连接需要显式结束，不可在每个 poll 周期反复要求断开。
void interrupted()
{
    Fixture f;
    assert(cubee_device_wifi(f.d, CUBEE_WIFI_LOST_IP) == CUBEE_OK);
    assert(cubee_device_recover(f.d, 10, 0, false).action == CUBEE_DISCONNECT_MQTT);
    assert(cubee_device_recover(f.d, 11, 0, false).action == CUBEE_IDLE);
    assert(cubee_device_disconnected(f.d, f.session) == CUBEE_OK);
    assert(cubee_device_wifi(f.d, CUBEE_WIFI_GOT_IP) == CUBEE_OK);
    assert(cubee_device_recover(f.d, 12, 0, false).action == CUBEE_IDLE);
    auto decision = cubee_device_recover(f.d, 1012, 0, false);
    assert(decision.action == CUBEE_RECONNECT_MQTT);
    assert(cubee_device_wifi(f.d, CUBEE_WIFI_DOWN) == CUBEE_OK);
    assert(cubee_device_recover(f.d, 1020, 0, false).action == CUBEE_DISCONNECT_MQTT);
    assert(cubee_device_disconnected(f.d, decision.session) == CUBEE_OK);
}

void failed_subscription()
{
    Fixture f(false);
    assert(cubee_device_suback(f.d, f.session, 12, 128) == CUBEE_REJECTED);
    assert(!cubee_device_ready(f.d));
    assert(cubee_device_recover(f.d, 2, 0, false).action == CUBEE_DISCONNECT_MQTT);
    assert(cubee_device_recover(f.d, 3, 0, false).action == CUBEE_IDLE);
}
} // namespace

// 新能力按路由选择。旧注册入口保留仅按 reqId 重放的约定。
void intent_and_cancel()
{
    static_assert(CUBEE_DEFERRED == 6, "preserve original result codes");
    const auto a = wire("r", R"(,"payload":{"enabled":true})");
    const auto b = wire("r", R"(,"payload":{"enabled":false})");
    Fixture legacy;
    assert(legacy.input(a) == CUBEE_OK && cubee_device_poll(legacy.d) == CUBEE_OK);
    assert(legacy.input(b) == CUBEE_REPLAY && legacy.actions == 1);

    static unsigned computed = 0;
    Fixture f(true, [](const cubee_message_t *m) -> uint64_t {
        assert(!m->intent);
        ++computed;
        assert(cJSON_GetObjectItemCaseSensitive(m->root, "payload") == m->payload);
        return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(m->payload, "enabled"));
    });
    f.expected_intent = 1;
    f.async = true;
    assert(!cubee_device_pending(f.d));
    assert(f.input(a) == CUBEE_OK && cubee_device_pending(f.d));
    assert(f.input(b) == CUBEE_REJECTED && f.sent.back().find("BAD_PAYLOAD") != std::string::npos);
    assert(cubee_device_poll(f.d) == CUBEE_OK && f.actions == 1);
    f.confirm = false;
    assert(cubee_device_complete(f.d, f.handle, CUBEE_CANCELLED) == CUBEE_OK);
    assert(f.sent.back().find("CANCELLED") != std::string::npos && cubee_device_pending(f.d));
    assert(cubee_device_puback(f.d, f.tickets.back()) == CUBEE_OK && !cubee_device_pending(f.d));
    f.confirm = true;
    assert(f.input(a) == CUBEE_REPLAY && f.sent.back().find("CANCELLED") != std::string::npos);
    assert(!f.changes && f.actions == 1 && computed == 3);
}

int main()
{
    intent_and_cancel();
    fragmented();
    invalid();
    failures();
    asynchronous();
    completion_during_replay();
    capacity();
    failed_eviction();
    interrupted();
    concurrent();
    failed_subscription();
    std::cout << "PASS C++: fragments, validation, ACK ordering, capacity, async, retries and stale events\n";
}
