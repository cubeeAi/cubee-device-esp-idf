"""生成临时测试签名与拒绝用例；私钥只在进程内使用，不写入正式固件。"""
import base64
import hashlib
import json
import pathlib
import sys
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec


def main():
    """输出用于真实 mbedTLS 验签的测试包，包含大整数和原文空白。"""
    output = pathlib.Path(sys.argv[1])
    output.mkdir(parents=True, exist_ok=True)
    key = ec.generate_private_key(ec.SECP256R1())
    public = key.public_key()
    der = public.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    key_id = hashlib.sha256(der).hexdigest()
    (output / "public.pem").write_bytes(public.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
    source_sha = hashlib.sha256(b"B" * 100000).hexdigest()
    target_sha = hashlib.sha256(b"A" * 100000).hexdigest()
    (output / "source.sha").write_text(source_sha, encoding="ascii")
    (output / "target.sha").write_text(target_sha, encoding="ascii")
    pem_literal = json.dumps((output / "public.pem").read_text(encoding="ascii"))
    (output / "cubee_ota_key.h").write_text(f"static const char CUBEE_OTA_PUBLIC_KEY_PEM[] = {pem_literal};\n", encoding="ascii")
    manifest = dict(schemaVersion=1, packageId=9007199254740993, productKey="TESTPRODUCT",
                    artifactType="FIRMWARE", moduleCode="MAIN", hardwareModel="TEST-BOARD",
                    version="1.2.1", fileSize=100000, sha256=target_sha, installHandler="firmware",
                    compatibleFrom=">=1.2.0 <2.0.0", dependencies=[], allowedOperations=["UPGRADE"],
                    productionAllowed=True, factoryOnly=False, credentialSensitive=False, signingKeyId=key_id)
    module = dict(moduleCode="MAIN", packageId=manifest["packageId"], artifactType="FIRMWARE",
                  fromVersion="1.2.0", fromSha256=source_sha, targetVersion="1.2.1", operationType="UPGRADE",
                  sequenceNo=0, downloadUrl="https://example.invalid/test.bin", fileSize=100000,
                  sha256=target_sha, signAlg="SHA256withECDSA", signingKeyId=key_id)
    command = dict(schemaVersion=1, type="ota.switch", reqId="unit-test-ota", ts=1790992800,
                   payload=dict(schemaVersion=1, reqId="unit-test-ota", productKey="TESTPRODUCT",
                                taskId=9223372036854775807, deviceTaskId=9007199254740995, attempt=1,
                                modules=[module], policy=dict(triggerMode="MANUAL", deadline=None,
                                allowRollback=True, rebootAfterInstall=True, timeoutSeconds=600)))
    cases = [("valid", {}, {}), ("lowercase-command", {}, {"moduleCode": "main"}),
             ("lowercase-manifest", {"moduleCode": "main"}, {}), ("hardware", {"hardwareModel": "other-board"}, {}),
             ("legacy-hardware", {"hardwareModel": "other-board-v1"}, {}),
             ("license", {"productionAllowed": False}, {}), ("dependency", {"dependencies": [dict(moduleCode="model", artifactType="MODEL", versionRange="1.0.0")]}, {}),
             ("range", {"compatibleFrom": "^1.0.0"}, {}), ("digest", {}, {"sha256": "c" * 64}),
             ("handler", {"installHandler": "unknown"}, {}), ("http", {}, {"downloadUrl": "http://example.invalid/test.bin"}),
             ("direction", {}, {"targetVersion": "1.1.0"})]
    for name, manifest_changes, module_changes in cases:
        current_manifest = manifest | manifest_changes
        original = json.dumps(current_manifest, ensure_ascii=False, indent=2).encode()
        module["signingPayload"] = base64.b64encode(original).decode()
        module["signature"] = base64.b64encode(key.sign(original, ec.ECDSA(hashes.SHA256()))).decode()
        current = json.loads(json.dumps(command))
        current["payload"]["modules"][0].update(module_changes)
        (output / f"{name}.json").write_text(json.dumps(current, separators=(",", ":")), encoding="utf-8")
        if name == "valid":
            # 五种模式共用同一份已签名清单，只有强制任务必须携带截止时间。
            for case, mode, deadline in [
                ("silent", "SILENT", None), ("scheduled", "SCHEDULED", None), ("gray", "GRAY", None),
                ("forced", "FORCED", "2030-01-01T00:00:00.123Z"),
                ("expired", "FORCED", "2025-01-01T00:00:00Z"), ("no-deadline", "FORCED", None),
                ("unknown", "OTHER", None), ("wrong-type", 1, None),
            ]:
                sample = json.loads(json.dumps(current))
                sample["payload"]["policy"].update(triggerMode=mode, deadline=deadline)
                (output / f"mode-{case}.json").write_text(json.dumps(sample), encoding="utf-8")
            invalid = json.loads(json.dumps(current))
            invalid["payload"]["modules"][0]["signature"] = base64.b64encode(bytes(72)).decode()
            (output / "signature.json").write_text(json.dumps(invalid), encoding="utf-8")
            # 平台全局 Jackson 将 Long 输出为字符串；签名覆盖转换后的原文，不能只改外层字段。
            string_manifest = current_manifest | {"packageId": str(current_manifest["packageId"]), "fileSize": str(current_manifest["fileSize"])}
            string_original = json.dumps(string_manifest, ensure_ascii=False, indent=2).encode()
            current["ts"] = str(current["ts"])
            for field in ("taskId", "deviceTaskId"):
                current["payload"][field] = str(current["payload"][field])
            string_module = current["payload"]["modules"][0]
            for field in ("packageId", "fileSize"):
                string_module[field] = str(string_module[field])
            string_module["signingPayload"] = base64.b64encode(string_original).decode()
            string_module["signature"] = base64.b64encode(key.sign(string_original, ec.ECDSA(hashes.SHA256()))).decode()
            (output / "string-longs.json").write_text(json.dumps(current), encoding="utf-8")

    # 双向操作各自签署目标清单；降级目标使用原低版本字节，保持摘要与镜像版本一致。
    directional_cases = [
        ("upgrade-both-operations", "UPGRADE", "1.2.0", "1.2.1", {}, {}),
        ("downgrade", "DOWNGRADE", "1.2.1", "1.2.0", {}, {}),
        ("downgrade-license", "DOWNGRADE", "1.2.1", "1.2.0", {"allowedOperations": ["UPGRADE"]}, {}),
        ("upgrade-license", "UPGRADE", "1.2.0", "1.2.1", {"allowedOperations": ["DOWNGRADE"]}, {}),
        ("downgrade-direction", "DOWNGRADE", "1.2.0", "1.2.1", {}, {}),
        ("downgrade-same-version", "DOWNGRADE", "1.2.1", "1.2.1", {}, {}),
        ("upgrade-same-version", "UPGRADE", "1.2.0", "1.2.0", {}, {}),
        ("reinstall", "REINSTALL", "1.2.0", "1.2.0", {"allowedOperations": ["REINSTALL"]}, {}),
        ("rollback-operation", "ROLLBACK", "1.2.1", "1.2.0", {"allowedOperations": ["ROLLBACK"]}, {}),
        ("unknown-operation", "FORCE", "1.2.1", "1.2.0", {}, {}),
        ("downgrade-range", "DOWNGRADE", "1.2.1", "1.2.0", {"compatibleFrom": "=1.2.2"}, {}),
        ("downgrade-digest", "DOWNGRADE", "1.2.1", "1.2.0", {}, {"sha256": "c" * 64}),
        ("downgrade-production", "DOWNGRADE", "1.2.1", "1.2.0", {"productionAllowed": False}, {}),
        ("downgrade-source", "DOWNGRADE", "1.2.1", "1.2.0", {}, {"fromSha256": "c" * 64}),
        ("downgrade-operations-type", "DOWNGRADE", "1.2.1", "1.2.0", {"allowedOperations": [1]}, {}),
        ("downgrade-no-operations", "DOWNGRADE", "1.2.1", "1.2.0", {"allowedOperations": None}, {}),
    ]
    for name, operation, from_version, target_version, manifest_changes, module_changes in directional_cases:
        current_manifest = manifest | dict(version=target_version,
            sha256=source_sha if target_version == "1.2.0" else target_sha,
            allowedOperations=["UPGRADE", "DOWNGRADE"]) | manifest_changes
        original = json.dumps(current_manifest, ensure_ascii=False, indent=2).encode()
        current = json.loads(json.dumps(command))
        current_module = current["payload"]["modules"][0]
        current_module.update(operationType=operation, fromVersion=from_version, targetVersion=target_version,
            fromSha256=source_sha if from_version == "1.2.0" else target_sha,
            sha256=current_manifest["sha256"], signingPayload=base64.b64encode(original).decode(),
            signature=base64.b64encode(key.sign(original, ec.ECDSA(hashes.SHA256()))).decode())
        current_module.update(module_changes)
        (output / f"{name}.json").write_text(json.dumps(current, separators=(",", ":")), encoding="utf-8")
        if name == "downgrade":
            current_module["signature"] = base64.b64encode(bytes(72)).decode()
            (output / "downgrade-signature.json").write_text(json.dumps(current), encoding="utf-8")

    # 同一兼容范围允许基线与中间版本跳升；每台设备的实际来源仍由命令单独冻结。
    forward_cases = [
        ("baseline-patch", "1.1.0", "1.1.2", ">=1.1.0 <1.1.2"),
        ("baseline-minor", "1.1.0", "1.2.0", ">=1.1.0 <1.2.0"),
        ("intermediate-minor", "1.1.1", "1.2.0", ">=1.1.0 <1.2.0"),
        ("baseline-excluded", "1.1.0", "1.2.0", ">=1.1.1 <1.2.0"),
        ("older-baseline", "1.0.9", "1.2.0", ">=1.1.0 <1.2.0"),
        ("frozen-source-mismatch", "1.1.1", "1.2.0", ">=1.1.0 <1.2.0"),
    ]
    for name, from_version, target_version, compatible_from in forward_cases:
        current_manifest = manifest | dict(version=target_version, compatibleFrom=compatible_from)
        original = json.dumps(current_manifest, ensure_ascii=False, indent=2).encode()
        current = json.loads(json.dumps(command))
        current["payload"]["modules"][0].update(operationType="UPGRADE", fromVersion=from_version,
            fromSha256=source_sha, targetVersion=target_version, sha256=target_sha,
            signingPayload=base64.b64encode(original).decode(),
            signature=base64.b64encode(key.sign(original, ec.ECDSA(hashes.SHA256()))).decode())
        (output / f"{name}.json").write_text(json.dumps(current, separators=(",", ":")), encoding="utf-8")


if __name__ == "__main__":
    main()
