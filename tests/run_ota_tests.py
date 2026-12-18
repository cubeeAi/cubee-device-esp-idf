"""使用生产 OTA 源码、真实 cJSON/mbedTLS 和 SDK 替身运行离线回归。"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


def main():
    """编译并运行协议、验签和跨重启安装测试；不连接或烧录设备。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--idf-path', required=True)
    parser.add_argument('--compiler', default='gcc')
    parser.add_argument('--optimize-size', action='store_true')
    parser.add_argument('--compat-sdk', type=Path, help='可选的 v0.2.1 源码目录，执行双向记录兼容测试')
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    source = root / 'components/cubee_ota/src'
    tests = root / 'tests/ota'
    output = root / 'build/ota-tests'
    output.mkdir(parents=True, exist_ok=True)
    fixture = output / 'fixtures'
    compiler = shutil.which(args.compiler)
    if not compiler:
        raise RuntimeError('未找到主机 C 编译器，请使用 --compiler 指定路径。')
    env = os.environ.copy()
    env['PATH'] = str(Path(compiler).parent) + os.pathsep + env['PATH']

    def run(command, capture=False, timeout=None):
        """执行有限的构建或测试命令；失败保留诊断并退出。"""
        result = subprocess.run([str(item) for item in command], env=env, timeout=timeout,
                                stdout=subprocess.PIPE if capture else None,
                                stderr=subprocess.STDOUT if capture else None)
        if result.returncode:
            if result.stdout:
                print(result.stdout.decode(errors='replace'))
            raise RuntimeError(f'OTA 回归失败：{command[0]}')

    run([sys.executable, tests / 'generate_ota_fixtures.py', fixture])
    json_dir = Path(args.idf_path) / 'components/json/cJSON'
    tls = Path(args.idf_path) / 'components/mbedtls/mbedtls'
    common = [compiler, '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-Werror', '-Wall', '-Wextra', '-DCJSON_HIDE_SYMBOLS',
              '-DMBEDTLS_CONFIG_FILE="ota_mbedtls_config.h"']
    # 与最终固件相同的优化档下验证生产协议、验签及持久化状态机。
    if os.environ.get('CUBEE_SANITIZE'):
        common += ['-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    if args.optimize_size:
        common += ['-Os']
    for include in [tests / 'stubs', fixture, source, source.parent / 'include', root / 'components/cubee_version/include', tests, json_dir, tls / 'include', tls / 'library']:
        common += ['-I', include]
    names = ['asn1parse', 'asn1write', 'base64', 'bignum', 'bignum_core', 'bignum_mod',
             'bignum_mod_raw', 'constant_time', 'ecp', 'ecp_curves', 'ecdsa', 'md', 'oid',
             'pem', 'pk', 'pk_ecc', 'pk_wrap', 'pkparse', 'pkwrite', 'platform', 'platform_util', 'sha256']
    objects = []
    for name in names:
        obj = output / f'{name}.o'
        run(common + ['-c', tls / f'library/{name}.c', '-o', obj], capture=True)
        objects.append(obj)
    for group in ['protocol', 'verify', 'runtime']:
        executable = output / f'ota_{group}.exe'
        sources = [tests / f'test_cubee_ota_{group}.c', source / 'cubee_ota_protocol.c', json_dir / 'cJSON.c']
        if group == 'runtime':
            sources += [root / 'components/cubee_version/src/version.c']
        if group != 'protocol':
            sources += [source / 'cubee_ota_verify.c'] + objects
        run(common + sources + ['-o', executable], capture=True)
        # 真实 worker 通过模拟队列退回，异常调度不得让主机测试无限阻塞。
        run([executable] + ([] if group == 'protocol' else [fixture]), timeout=60)

    if args.compat_sdk:
        # 各版本使用自己的类型、实现和模拟平台，只共用本轮生成的签名夹具与加密库。
        legacy = args.compat_sdk.resolve()
        version = (legacy / 'components/cubee_ota/idf_component.yml').read_text(encoding='utf-8')
        if (legacy == root or not (legacy / 'tests/ota/test_cubee_ota_runtime.c').is_file()
                or not version.startswith('version: "0.2.1"')):
            raise ValueError('--compat-sdk 需要独立的 v0.2.1 源码目录')
        binaries = []
        for name, sdk in [('v021', legacy), ('current', root)]:
            directory = sdk / 'tests/ota'
            ota = sdk / 'components/cubee_ota'
            ver = sdk / 'components/cubee_version'
            executable = output / f'compat_{name}.exe'
            includes = ['-I', directory, '-I', directory / 'stubs', '-I', ota / 'src',
                        '-I', ota / 'include', '-I', ver / 'include']
            sources = [tests / 'test_cubee_ota_compat.c', ota / 'src/cubee_ota_protocol.c',
                       ota / 'src/cubee_ota_verify.c', ver / 'src/version.c', json_dir / 'cJSON.c']
            run([compiler] + includes + common[1:] + sources + objects + ['-o', executable], capture=True)
            binaries.append(executable)
        # 以 A 接单、B 恢复、A 再次启动的顺序跑两个方向。每次启动只读前一版的原始快照。
        first, last = output / 'accepted.bin', output / 'settled.bin'
        for writer, reader in (binaries, binaries[::-1]):
            for stage, result in [('queued', 'FAILED'), ('install', 'SUCCESS'), ('install', 'ROLLED_BACK')]:
                run([writer, stage, fixture, first, first], timeout=60)
                run([reader, result, fixture, first, last], timeout=60)
                run([writer, 'replay', fixture, last, first], timeout=60)
                if first.read_bytes() != last.read_bytes():
                    raise RuntimeError('跨版本终态重放改写了已保存的记录')
                print(f'PASS: legacy {writer.name} -> {reader.name} -> replay {result}')


if __name__ == '__main__':
    main()
