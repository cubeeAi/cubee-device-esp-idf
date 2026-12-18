// SPDX-License-Identifier: Apache-2.0
// 从 deskpetv1 4d4ee5e 提取，改用组件内部命名空间，保留恢复与代次校验。
#include "network_recovery.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace cubee;
Signals station()
{
    Signals s;
    s.enabled = true;
    s.wifi_started = true;
    return s;
}

// 按真实事件顺序推进关联和 DHCP；暂停、停止和恢复门控仍可拒绝事件。
bool acquire_ip(ConnectionState &state)
{
    state.associated();
    return state.got_ip();
}

int main()
{
    // 首次采样前已同步失败，仍然遵守首轮 1～2 秒退避窗口。
    {
        Recovery r;
        auto s = station();
        s.ip_ready = s.mqtt_enabled = s.mqtt_waiting = true;
        s.mqtt_failures = 1;
        assert(r.poll(s, 0, 0).action == Action::None);
        assert(r.poll(s, 999, 0).action == Action::None);
        assert(r.poll(s, 1000, 0).action == Action::ReconnectMqtt);
    }
    // 丢失回调不能让连接重叠；同步失败也必须延迟重试。
    {
        Recovery r;
        auto s = station();
        assert(r.poll(s, 0, 0).action == Action::ConnectWifi);
        assert(r.poll(s, 19999, 0).action == Action::None);
        assert(r.poll(s, 20000, 0).action == Action::None);
        assert(r.poll(s, 20999, 0).action == Action::None);
        assert(r.poll(s, 21000, 0).action == Action::ConnectWifi);
        r.failed(Action::ConnectWifi, 21000, 0);
        assert(r.poll(s, 22999, 0).action == Action::None);
        assert(r.poll(s, 23000, 0).action == Action::ConnectWifi);
    }
    // 连续失败时扩大随机等待窗口，避免按事件速率尝试重连。
    {
        Recovery r;
        auto s = station();
        r.poll(s, 0, 0);
        uint64_t now = 0;
        for (unsigned i = 0; i < 10; ++i) {
            ++s.wifi_failures;
            assert(r.poll(s, now, UINT32_MAX).action == Action::None);
            const auto before = r.poll(s, now + 999, 0);
            assert(before.action == Action::None);
            // 本用例只观察退避，禁止升级为驱动重启。
            s.ota_busy = true;
            auto action = r.poll(s, now + 30000, 0);
            assert(action.action == Action::ConnectWifi);
            now += 30000;
        }
    }
    // 十分钟滑动窗口最多三次无线恢复，两次至少相隔 120 秒。
    {
        Recovery r;
        auto s = station();
        r.poll(s, 0, 0);
        assert(r.poll(s, 59999, 0).action != Action::RestartWifi);
        assert(r.poll(s, 60000, 0).action == Action::RestartWifi);
        assert(r.poll(s, 179999, 0).action != Action::RestartWifi);
        assert(r.poll(s, 180000, 0).action == Action::RestartWifi);
        assert(r.poll(s, 300000, 0).action == Action::RestartWifi);
        assert(r.poll(s, 420000, 0).action != Action::RestartWifi);
        assert(r.poll(s, 659999, 0).action != Action::RestartWifi);
        assert(r.poll(s, 660000, 0).action == Action::RestartWifi);
    }
    // 升级期间禁止重启驱动，暂停或配网期间禁止一切恢复动作。
    {
        Recovery r;
        auto s = station();
        s.ota_busy = true;
        r.poll(s, 0, 0);
        assert(r.poll(s, 60000, 0).action != Action::RestartWifi);
        s.ota_busy = false;
        assert(r.poll(s, 60001, 0).action == Action::RestartWifi);
        s.enabled = false;
        assert(r.poll(s, 1000000, 0).action == Action::None);
    }
    // 只有拿到 IP 且客户端已进入等待态才允许自动重连。
    {
        Recovery r;
        auto s = station();
        s.mqtt_enabled = true;
        s.mqtt_waiting = true;
        assert(r.poll(s, 0, 0).action == Action::ConnectWifi);
        s.ip_ready = true;
        s.mqtt_waiting = false;
        assert(r.poll(s, 1, 0).action == Action::None);
        s.mqtt_waiting = true;
        assert(r.poll(s, 2, 0).action == Action::ReconnectMqtt);
        ++s.mqtt_failures;
        assert(r.poll(s, 3, 0).action == Action::None);
        assert(r.poll(s, 1002, 0).action == Action::None);
        assert(r.poll(s, 1003, 0).action == Action::ReconnectMqtt);
    }
    // 即使 MQTT 长期离线，也不能重启已获地址的无线站点。
    {
        Recovery r;
        auto s = station();
        s.ip_ready = true;
        s.mqtt_enabled = true;
        r.poll(s, 0, 0);
        for (uint64_t now = 180000; now <= 86400000; now += 30000) {
            s.transport_failed = (now / 30000) % 2;
            assert(r.poll(s, now, 0).action != Action::RestartWifi);
        }
    }
    // 恢复 IP 后结束无线离线计时，MQTT 就绪时间独立累计。
    {
        Recovery r;
        auto s = station();
        s.mqtt_enabled = true; s.transport_failed = true; s.ota_busy = true;
        r.poll(s, 0, 0); r.poll(s, 300000, 0);
        s.ip_ready = true; s.ota_busy = false;
        assert(r.poll(s, 300001, 0).action == Action::None);
        assert(r.poll(s, 480001, 0).action == Action::None);
        assert(r.mqtt_offline_ms(480001) == 180000);
    }
    // 短暂连接不能清零累计退避。
    {
        Recovery r;
        auto s = station();
        s.ota_busy = true;
        r.poll(s, 0, 0);
        ++s.wifi_failures; r.poll(s, 1, 0);
        ++s.wifi_failures; r.poll(s, 2, 0);
        s.ip_ready = true; s.mqtt_enabled = true; s.mqtt_connected = true; s.mqtt_ready = true;
        r.poll(s, 3, 0);
        s.ip_ready = false; s.mqtt_connected = false; ++s.wifi_failures;
        r.poll(s, 1003, 0);
        assert(r.poll(s, 5002, 0).action == Action::None);
        assert(r.poll(s, 5003, 0).action == Action::ConnectWifi);
    }
    // 验证单调时钟跨越旧版 32 位毫秒回绕点。
    {
        Recovery r;
        auto s = station();
        const uint64_t start = UINT32_MAX - uint64_t{1000};
        r.poll(s, start, 0);
        assert(r.poll(s, start + 60000, 0).action == Action::RestartWifi);
    }
    // 旧连接回调不能激活新一代网络。
    {
        ConnectionState state;
        state.signals = station();
        assert(acquire_ip(state));
        state.attach_mqtt();
        assert(state.mqtt_connected());
        state.lost_ip();
        assert(!state.signals.mqtt_connected && state.disconnect_requested);
        assert(acquire_ip(state));
        state.signals.transport_failed = true;
        assert(!state.mqtt_connected());
        assert(state.signals.transport_failed);
        state.mqtt_disconnected();
        assert(!state.disconnect_requested && state.signals.mqtt_waiting);
        assert(state.begin_reconnect(state.wifi_generation));
        assert(state.mqtt_connected());
    }
    // 暂停或停止期间的迟到事件不得标记 IP 就绪。
    {
        ConnectionState state;
        state.signals.enabled = true;
        assert(!acquire_ip(state));
        state.signals.wifi_started = true;
        state.signals.enabled = false;
        assert(!acquire_ip(state));
        state.attach_mqtt();
        assert(!state.mqtt_connected());
    }
    // 快照间多次故障保留计数，重复丢失 IP 具有幂等性。
    {
        ConnectionState state;
        state.signals = station();
        acquire_ip(state);
        state.attach_mqtt();
        state.lost_ip();
        const auto generation = state.wifi_generation;
        state.lost_ip();
        assert(state.wifi_generation == generation);
        for (unsigned n = 0; n < 100; ++n) state.mqtt_disconnected();
        assert(state.signals.mqtt_failures == 100);
    }
    // 失败的驱动重启仍消耗恢复预算。
    {
        Recovery r;
        auto s = station();
        r.poll(s, 0, 0);
        assert(r.poll(s, 60000, 0).action == Action::RestartWifi);
        s.wifi_started = false;
        r.failed(Action::RestartWifi, 60000, 0);
        for (uint64_t now = 60250; now < 180000; now += 250)
            assert(r.poll(s, now, 0).action == Action::None);
        assert(r.poll(s, 180000, 0).action == Action::RestartWifi);
    }
    // 稳定在线后重新计算退避，保留无线重启的滑动窗口。
    {
        Recovery r;
        auto s = station();
        s.ota_busy = true;
        r.poll(s, 0, 0);
        for (unsigned n = 1; n <= 4; ++n) { ++s.wifi_failures; r.poll(s, n, 0); }
        s.ip_ready = true; s.mqtt_enabled = true; s.mqtt_connected = true; s.mqtt_ready = true;
        r.poll(s, 10, 0);
        r.poll(s, 120010, 0);
        s.ip_ready = false; s.mqtt_connected = false; ++s.wifi_failures;
        r.poll(s, 120011, 0);
        assert(r.poll(s, 121010, 0).action == Action::None);
        assert(r.poll(s, 121011, 0).action == Action::ConnectWifi);
    }

    // 只有本轮两条有效订阅确认都到达后才允许执行业务。
    {
        ConnectionState state; state.signals = station(); acquire_ip(state); state.attach_mqtt();
        assert(state.mqtt_connected() && !state.signals.mqtt_ready);
        state.subscriptions_requested(21, 22);
        assert(!state.subscription_acknowledged(999, 0));
        assert(!state.subscription_acknowledged(22, 1));
        assert(!state.subscription_acknowledged(22, 1));
        assert(state.subscription_acknowledged(21, 0));
        assert(state.signals.mqtt_ready);
        assert(!state.subscription_acknowledged(21, 0)); // 只能触发一次就绪转换。
        state.lost_ip();
        assert(!state.signals.mqtt_ready && state.subscription_ack_mask == 0);
    }
    // 拒绝、错误和超出请求等级的授权不能放行。
    {
        for (int grant : {-1, 2, 0x80}) {
            ConnectionState state; state.signals = station(); acquire_ip(state); state.attach_mqtt();
            state.mqtt_connected(); state.subscriptions_requested(31, 32);
            assert(!state.subscription_acknowledged(31, grant));
            assert(state.signals.mqtt_subscriptions_failed && !state.signals.mqtt_ready);
            assert(!state.subscription_acknowledged(32, 1));
        }
    }
    // 订阅失败、零编号和重复编号均判为会话失效。
    {
        for (auto ids : {std::array<int, 2>{{-1, 12}}, {{0, 12}}, {{12, 12}}}) {
            ConnectionState state; state.signals = station(); acquire_ip(state); state.attach_mqtt();
            state.mqtt_connected(); state.subscriptions_requested(ids[0], ids[1]);
            assert(state.signals.mqtt_subscriptions_failed && !state.signals.mqtt_ready);
        }
    }
    // 订阅等待满 30 秒只请求一次 MQTT 断开，保留现有 IP。
    {
        Recovery r; auto s = station();
        s.ip_ready = true; s.mqtt_enabled = true; s.mqtt_connected = true;
        s.mqtt_connections = 1;
        assert(r.poll(s, 0, 0).action == Action::None);
        assert(r.poll(s, 29999, 0).action == Action::None);
        assert(r.poll(s, 30000, 0).action == Action::DisconnectMqtt);
        assert(r.poll(s, 60000, 0).action == Action::None);
        r.failed(Action::DisconnectMqtt, 60000, 0);
        assert(r.poll(s, 61999, 0).action == Action::None);
        assert(r.poll(s, 62000, 0).action == Action::DisconnectMqtt);
    }
    // 两次采样间快速重连，订阅超时应重新计算。
    {
        Recovery r; auto s = station();
        s.ip_ready = true; s.mqtt_enabled = true; s.mqtt_connected = true; s.mqtt_connections = 1;
        r.poll(s, 0, 0);
        ++s.mqtt_connections; // 工作线程可能错过很短的掉线过程。
        assert(r.poll(s, 29000, 0).action == Action::None);
        assert(r.poll(s, 30000, 0).action == Action::None);
        assert(r.poll(s, 59000, 0).action == Action::DisconnectMqtt);
    }
    // 拒绝订阅后及时断开，无线恢复预算独立。
    {
        Recovery r; auto s = station();
        s.ip_ready = true; s.mqtt_enabled = true; s.mqtt_connected = true;
        s.mqtt_subscriptions_failed = true;
        assert(r.poll(s, 0, 0).action == Action::DisconnectMqtt);
        assert(r.poll(s, 180000, 0).action == Action::None);
        s.ip_ready = false; s.mqtt_connected = false;
        r.poll(s, 180001, 0);
        assert(r.poll(s, 240001, 0).action == Action::RestartWifi);
    }
    // 暂停或旧连接的迟到确认不能激活业务。
    {
        ConnectionState state; state.signals = station(); acquire_ip(state); state.attach_mqtt();
        state.mqtt_connected(); state.subscriptions_requested(41, 42);
        state.signals.enabled = false;
        assert(!state.subscription_acknowledged(41, 1));
        state.signals.enabled = true; state.mqtt_disconnected(); assert(state.begin_reconnect(state.wifi_generation));
        state.mqtt_connected(); state.subscriptions_requested(51, 52);
        assert(!state.subscription_acknowledged(41, 1));
        assert(!state.subscription_acknowledged(42, 1));
        assert(!state.subscription_acknowledged(51, 1));
        assert(state.subscription_acknowledged(52, 1));
    }
    // 长期未获订阅确认的连接不能重置累计退避。
    {
        Recovery r; auto s = station();
        s.ip_ready = true; s.mqtt_enabled = true; s.mqtt_waiting = true;
        r.poll(s, 0, 0);
        for (unsigned n = 1; n <= 4; ++n) { ++s.mqtt_failures; r.poll(s, n, 0); }
        s.mqtt_connected = true; s.mqtt_waiting = false; s.mqtt_connections = 1;
        assert(r.poll(s, 10, 0).action == Action::None);
        assert(r.poll(s, 120010, 0).action == Action::DisconnectMqtt);
        s.mqtt_connected = false; s.mqtt_waiting = true; ++s.mqtt_failures;
        r.poll(s, 120011, 0);
        assert(r.poll(s, 121011, 0).action == Action::None);
        assert(r.poll(s, 135011, 0).action == Action::ReconnectMqtt);
    }
    // 至少一次普通恢复且连续无 IP 达三分钟才升级，同轮优先级和预算均有边界。
    {
        Recovery r; auto s = station();
        r.poll(s, 0, 0);
        assert(r.poll(s, 60000, 0).action == Action::RestartWifi);
        ++s.wifi_restart_attempts;
        assert(r.poll(s, 179999, 0).action != Action::RebuildWifi);
        assert(r.poll(s, 180000, 0).action == Action::RebuildWifi);
        assert(r.poll(s, 180001, 0).action != Action::RebuildWifi);
        for (uint64_t now = 180250; now < 780000; now += 250)
            assert(r.poll(s, now, 0).action != Action::RebuildWifi);
        assert(r.poll(s, 780000, 0).action == Action::RebuildWifi);
    }
    // 没有真正执行过普通恢复时，不能仅凭一个陈旧的离线时钟直接卸载驱动。
    {
        Recovery r; auto s = station();
        r.poll(s, 0, 0);
        assert(r.poll(s, 60000, 0).action == Action::RestartWifi);
        assert(r.poll(s, 180000, 0).action == Action::RestartWifi);
    }
    // 新关联是真实进展，给 DHCP 六十秒；等待期间既不重连也不重建驱动。
    {
        Recovery r; auto s = station();
        r.poll(s, 0, 0); r.poll(s, 60000, 0); ++s.wifi_restart_attempts;
        s.wifi_associated = true; ++s.wifi_associations;
        assert(r.poll(s, 179000, 0).action == Action::None);
        assert(r.poll(s, 238999, 0).action == Action::None);
        assert(r.poll(s, 239000, 0).action == Action::RebuildWifi);
    }
    // 获得 IP、OTA 和暂停分别阻止升级；MQTT 故障不能触发新的深度恢复。
    {
        for (unsigned protection = 0; protection < 3; ++protection) {
            Recovery r; auto s = station(); r.poll(s, 0, 0); r.poll(s, 60000, 0);
            ++s.wifi_restart_attempts;
            if (protection == 0) s.ip_ready = true;
            if (protection == 1) s.ota_busy = true;
            if (protection == 2) s.enabled = false;
            assert(r.poll(s, 180000, 0).action != Action::RebuildWifi);
        }
        Recovery r; auto s = station(); s.ip_ready = true; s.wifi_restart_attempts = 4;
        r.poll(s, 0, 0);
        for (uint64_t now = 180000; now < 86400000; now += 30000) {
            ++s.mqtt_failures;
            const auto a = r.poll(s, now, 0).action;
            assert(a != Action::RebuildWifi && a != Action::RestartWifi);
        }
    }
    // 失败的重建仍消耗预算；短暂上线和暂停也不能重置十分钟冷却。
    {
        Recovery r; auto s = station(); r.poll(s, 0, 0); r.poll(s, 60000, 0);
        ++s.wifi_restart_attempts;
        assert(r.poll(s, 180000, 0).action == Action::RebuildWifi);
        r.failed(Action::RebuildWifi, 180000, 0);
        s.ip_ready = true; r.poll(s, 181000, 0);
        s.ip_ready = false; r.poll(s, 182000, 0);
        s.enabled = false; r.poll(s, 183000, 0);
        s.enabled = true; r.poll(s, 184000, 0);
        ++s.wifi_restart_attempts;
        for (uint64_t now = 184250; now < 780000; now += 250)
            assert(r.poll(s, now, 0).action != Action::RebuildWifi);
    }
    // 恢复过程中旧 START、关联、IP 和 MQTT 回调不能重新启用业务。
    {
        ConnectionState state; state.signals = station();
        assert(state.begin_wifi_recovery(true));
        state.signals.wifi_started = true; // 即使迟到 START 误设标志，恢复门控仍阻止旧 IP。
        state.associated();
        assert(!state.got_ip() && !state.mqtt_connected());
        state.finish_wifi_recovery(false);
        assert(state.wifi_recovering && !acquire_ip(state));
        assert(state.begin_wifi_recovery(false));
        state.finish_wifi_recovery(true);
        assert(!state.wifi_recovering && acquire_ip(state));
        assert(state.signals.wifi_rebuild_attempts == 1 && state.signals.wifi_restart_attempts == 1);
    }
    // 决定过期或主任务已申请暂停时，不允许接管当前连接。
    {
        ConnectionState state; state.signals = station(); acquire_ip(state);
        const auto generation = state.wifi_generation;
        assert(!state.begin_wifi_recovery(true));
        assert(state.signals.ip_ready && state.wifi_generation == generation);
        state.lost_ip(); state.signals.enabled = false;
        assert(!state.begin_wifi_recovery(true));
    }
    // 已决定重连后短暂丢 IP 或进入配网，旧请求不能消耗新连接的机会。
    {
        ConnectionState s; s.signals = station(); assert(acquire_ip(s)); s.attach_mqtt();
        s.mqtt_disconnected();
        const auto old = s.wifi_generation;
        s.lost_ip();
        assert(!s.begin_reconnect(s.wifi_generation));
        assert(acquire_ip(s) && !s.begin_reconnect(old) && s.signals.mqtt_waiting);
        s.signals.enabled = false;
        assert(!s.begin_reconnect(s.wifi_generation));
        s.signals.enabled = true;
        assert(s.begin_reconnect(s.wifi_generation));
        assert(!s.begin_reconnect(s.wifi_generation));
        assert(s.mqtt_connected());
        s.subscriptions_requested(71, 72);
        assert(!s.subscription_acknowledged(71, 1));
        assert(s.subscription_acknowledged(72, 1));
        assert(!s.begin_reconnect(old) && s.signals.mqtt_ready);
    }
    // 启动等待到期后，原关联仍享有独立的 DHCP 预算，迟到的有效 IP 可以正常启动 MQTT。
    {
        Recovery recovery;
        ConnectionState s; s.signals = station();
        assert(recovery.poll(s.signals, 0, 0).action == Action::ConnectWifi);
        assert(s.associated());
        for (uint64_t now = 14900; now <= 65000; now += 100)
            assert(recovery.poll(s.signals, now, 0).action == Action::None);
        assert(s.got_ip());
        s.attach_mqtt();
        assert(s.mqtt_connected());
        assert(recovery.poll(s.signals, 65001, 0).action == Action::None);
    }
    std::cout << "PASS recovery policy and generation guards\n";
}
