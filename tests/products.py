"""离线检查脚手架的全部选配组合、路径隔离和拒绝覆盖。"""
from itertools import combinations
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
generator = runpy.run_path(str(root / "tools/new_product.py"))
create = generator["create"]
extras = generator["BASE_EXTRAS"]

with TemporaryDirectory(dir=root / "build") as temp:
    for count in range(len(extras) + 1):
        for names in combinations(extras, count):
            for deskpet in (False, True):
                out = Path(temp) / ("sample_" + "_".join(names) + str(deskpet))
                create(out, "TEST", names, deskpet)
                manifest = (out / "main/idf_component.yml").read_text()
                selected = {"session", "identity", *names}
                if "ota" in names:
                    selected.discard("version")
                assert manifest.count('version: "v0.4.0"') == len(selected)
                for part in selected:
                    assert f"  cubee_{part}:\n" in manifest
                    assert f"path: components/cubee_{part}\n" in manifest
                assert "../" not in manifest + (out / "CMakeLists.txt").read_text()
                defaults = (out / "sdkconfig.defaults").read_text()
                assert ("CONFIG_MQTT_POLL_READ_TIMEOUT_MS=50" in defaults) == deskpet
                assert ("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y" in defaults) == ("ota" in names)
                parts = (out / "partitions.csv").read_text()
                assert "factory_nvs" in parts and "readonly" in parts
                assert ("ota_state" in parts) == ("ota" in names)
                assert not (out / "dependencies.lock").exists()
    # 目标存在、配置包含换行或项目名含 CMake 语句时禁止改写文件。
    for dest, key in [(out, "TEST"), (Path(temp) / "bad", "a\nx"), (Path(temp) / "bad)", "a")]:
        try:
            create(dest, key, [], False)
        except (ValueError, FileExistsError):
            pass
        else:
            raise AssertionError("应拒绝不安全的生成参数")
    assert (out / "main/idf_component.yml").read_text() == manifest
print("PASS: 32 product profiles, pinned dependencies and no overwrite")

# 开发版组件按需复制，普通工程仍走上面的完整标签回归。
with TemporaryDirectory(dir=root / "build") as temp:
    for name, extra in {"board": set(), "audio": set(), "camera": set(), "media_session": set(),
                        "rtc": set(), "voice": {"audio", "rtc"}}.items():
        out = Path(temp) / name
        create(out, "TEST", [name], False)
        want = {"board", "device", "identity", "session", name} | extra
        assert {p.name for p in (out / "components").iterdir()} == {"cubee_" + n for n in want}
        assert ("rtc" in want) == (out / "tools/prepare_livekit.py").exists()
        assert not (out / "components/cubee_rtc/vendor").exists()
        assert "esp32s3" in (out / "CMakeLists.txt").read_text()
        assert ("16MB" in (out / "sdkconfig.defaults").read_text()) == ("rtc" in want)
    out = Path(temp) / "combined"
    create(out, "", ["voice", "ota", "camera", "media_session", "provisioning"], True)
    assert (out / "components/cubee_version").exists()
    assert (out / "components/cubee_provisioning/cubee_setup.html").is_file()
    assert "ota_1" in (out / "partitions.csv").read_text()
    for bad in ("rtc", "voice"):
        try:
            create(Path(temp) / "invalid", "", [bad, "net_diag"], False)
        except ValueError as exc:
            assert "net_diag" in str(exc)
        else:
            raise AssertionError("不兼容的 IDF 版本应在写文件前被拒绝")
print("PASS: optional media closure, RTC isolation and conflicting IDF versions")
