"""从 SDK 内置示例创建独立的 ESP-IDF 消费工程。只生成文件，不下载依赖或刷写设备。"""
import argparse
from pathlib import Path
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
TEMPLATE = ROOT / "examples/product"
REPO = "https://github.com/cubeeAi/cubee-device-esp-idf.git"
EXTRAS = ("version", "ota", "net_diag", "provisioning")


def create(output, key, extras, deskpet):
    """所有依赖固定到同一版本。限定源文件清单，避免复制本机配置、构建结果和锁文件。"""
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]{0,62}", output.name):
        raise ValueError("工程目录名须以英文字母开头，仅含字母、数字、下划线和连字符，最长 63 字符")
    if key and not re.fullmatch(r"[A-Za-z0-9_.-]{1,100}", key):
        raise ValueError("产品标识仅支持字母、数字、点、下划线和连字符，最长 100 字符")
    names = ["identity", "session"] + [name for name in EXTRAS if name in extras]
    if "ota" in extras and "version" in names:
        names.remove("version")  # OTA 已经声明同仓库版本组件。
    manifest = ["dependencies:"]
    for name in names:
        component = "cubee_" + name
        manifest.extend([f"  {component}:", f'    git: "{REPO}"',
                         f'    path: components/{component}', '    version: "v0.4.0"'])

    defaults = (TEMPLATE / "sdkconfig.defaults").read_text(encoding="utf-8")
    defaults += (ROOT / "profiles/session.defaults").read_text(encoding="utf-8")
    if deskpet:
        defaults += (ROOT / "profiles/deskpet.defaults").read_text(encoding="utf-8")
    if key:
        defaults += f'CONFIG_CUBEE_PRODUCT_KEY="{key}"\n'
    if "ota" in extras:
        defaults += "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y\n"

    # 独立工程不依赖原 SDK 的相对路径。目录只能新建，禁止覆盖已有产品内容。
    cmake = (TEMPLATE / "CMakeLists.txt").read_text(encoding="utf-8")
    lines = [line for line in cmake.splitlines() if not line.startswith("set(SDKCONFIG_DEFAULTS ")]
    cmake = "\n".join(lines).replace("project(cubee_product)", f"project({output.name})")
    output.mkdir(parents=True, exist_ok=False)
    (output / "main").mkdir()
    for name in ("main.c", "CMakeLists.txt", "Kconfig.projbuild"):
        shutil.copyfile(TEMPLATE / "main" / name, output / "main" / name)
    partition = "partitions_ota.csv" if "ota" in extras else "partitions.csv"
    shutil.copyfile(TEMPLATE / partition, output / "partitions.csv")
    (output / "CMakeLists.txt").write_text(cmake + "\n", encoding="utf-8")
    (output / "main/idf_component.yml").write_text("\n".join(manifest) + "\n", encoding="utf-8")
    (output / "sdkconfig.defaults").write_text(defaults, encoding="utf-8")
    (output / ".gitignore").write_text("build*/\nmanaged_components/\nsdkconfig\nsdkconfig.old\n", encoding="utf-8")


def main():
    """只接收公开产品标识。网络凭据与设备密钥不通过命令行或模板流转。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="新建的工程目录")
    parser.add_argument("--product-key", default="", help="出厂产品标识，省略时需在 menuconfig 中填写")
    parser.add_argument("--with", dest="extras", nargs="+", choices=EXTRAS, default=[],
                        help="附加组件，仅声明依赖和构建要求，不自动开启服务")
    parser.add_argument("--deskpet", action="store_true", help="启用常供电桌宠低延迟配置")
    args = parser.parse_args()
    try:
        create(args.output, args.product_key, args.extras, args.deskpet)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(f"已生成 {args.output}，请核对新板分区和出厂信息，按物模型注册命令。")


if __name__ == "__main__":
    main()
