#!/usr/bin/env bash
# 在主机上链接消费工程使用的 IDF cJSON，避免另引入解析器或模拟协议核心。
set -euo pipefail
cd "$(dirname "$0")/.."
: "${IDF_PATH:?请先激活 ESP-IDF 5.5.3}"
json="$IDF_PATH/components/json/cJSON"
sdk=components/cubee_device
out=build/host
mkdir -p "$out"
flags=(-Wall -Wextra -Werror -g -O1 -I"$sdk/include" -I"$sdk/src/core" -I"$json")
if [[ ${1:-} == --sanitize ]]; then
    # 关闭 PIE 避免部分 Linux 主机的地址布局与 ASan 冲突。
    flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
cxx=(g++ -std=c++17 -fno-exceptions -pthread "${flags[@]}")
# 公共入口按 C11 独立编译，只有链接步骤使用 C++ 驱动。
cc -std=c11 "${flags[@]}" -c "$json/cJSON.c" -o "$out/json.o"
cc -std=c11 "${flags[@]}" -c examples/command/main/main.c -o "$out/main.o"
objects=("$out/json.o")
# 模拟擦除与断电，实际执行配置、归档、回读、覆盖和重试逻辑。
cc -std=c11 -D_POSIX_C_SOURCE=200809L "${flags[@]}" -Icomponents/cubee_log/include -Itests/log_stubs tests/log_stubs/flash.c \
    components/cubee_log/src/cubee_log.c components/cubee_log/src/cubee_log_store.c \
    tests/diagnostic_log.c "$out/json.o" -o "$out/diagnostic_log"
"$out/diagnostic_log"
for source in "$sdk"/src/core/*.cpp; do
    obj="$out/$(basename "$source" .cpp).o"
    "${cxx[@]}" -c "$source" -o "$obj"
    objects+=("$obj")
done
"${cxx[@]}" "$out/main.o" "${objects[@]}" -o "$out/c_example"
"$out/c_example"
# 复用原始恢复状态机用例，另跑跨线程回执和失败恢复场景。
for suite in recovery protocol; do
    "${cxx[@]}" "tests/$suite.cpp" "${objects[@]}" -o "$out/$suite"
    timeout 30 "$out/$suite"
done
# 单独验证无需网络或 Flash 的诊断、表单及精确字节边界。
portal=components/cubee_provisioning/src
cc -std=c11 "${flags[@]}" -Icomponents/cubee_net_diag/include -I"$portal" \
    "$portal/form.c" tests/optional.c -o "$out/optional"
"$out/optional"
# 模拟出厂存储和客户端事件，链接真实协议核心、身份读取和会话组件。
cc -std=c11 "${flags[@]}" -Itests/adapter_stubs -Icomponents/cubee_identity/include \
    components/cubee_identity/src/identity.c tests/identity.c -o "$out/identity"
"$out/identity"
"${cxx[@]}" -Itests/adapter_stubs -Icomponents/cubee_session/include \
    tests/session.cpp components/cubee_session/src/session.cpp "${objects[@]}" -o "$out/session"
timeout 30 "$out/session"
python3 tests/products.py
# 媒体组件在主机替换板级回调与房间传输，依旧按 C11 编译公共入口。
media=(-Icomponents/cubee_session/include -Itests/adapter_stubs)
media_objects=("$out/json.o")
for name in board audio media_session camera rtc voice; do
    media+=("-Icomponents/cubee_$name/include")
    if [[ $name != voice ]]; then
        cc -std=c11 "${flags[@]}" "${media[@]}" -c "components/cubee_$name/src/$name.c" -o "$out/media_$name.o"
        media_objects+=("$out/media_$name.o")
    fi
done
g++ -std=c++20 -fno-exceptions -pthread "${flags[@]}" "${media[@]}" tests/media.cpp \
    components/cubee_voice/src/*.cpp "${media_objects[@]}" -o "$out/media"
timeout 30 "$out/media"
