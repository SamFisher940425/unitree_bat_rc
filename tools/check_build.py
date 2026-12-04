#!/usr/bin/env python3
"""Inspect local build files only. Never connect to or write a device."""
import argparse
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
from zoneinfo import ZoneInfo

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "firmware" / "build"
SDK_COMMIT = "880a203ae603d08a94d06aa01e0d6761958e5e9e"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    sdk = Path(os.environ["IDF_PATH"])
    require(git("-C", str(sdk), "rev-parse", "HEAD") == SDK_COMMIT, "Unexpected SDK commit")
    sys.path.insert(0, str(sdk / "components" / "partition_table"))
    import gen_esp32part

    partitions = gen_esp32part.PartitionTable.from_binary((BUILD / "partition_table/partition-table.bin").read_bytes())
    expected = gen_esp32part.PartitionTable.from_csv((ROOT / "firmware/partitions.csv").read_text())
    partitions.verify()
    partitions.verify_size_fits(4 * 1024 * 1024)
    fields = lambda p: (p.name, p.type, p.subtype, p.offset, p.size, p.get_flags_list())
    require([fields(p) for p in partitions] == [fields(p) for p in expected], "Built partition table differs from source")
    slots = [p for p in partitions if p.type == gen_esp32part.APP_TYPE]
    require(len(slots) == 2 and {p.name for p in slots} == {"ota_0", "ota_1"}, "Expected exactly two OTA slots")
    require(all(p.size == 0x1f0000 for p in slots), "Unexpected OTA capacity")

    config = json.loads((BUILD / "config/sdkconfig.json").read_text())
    required = {"IDF_TARGET": "esp32c3", "ESPTOOLPY_FLASHSIZE": "4MB", "ESP_DEFAULT_CPU_FREQ_MHZ": 160,
                "BOOTLOADER_APP_ROLLBACK_ENABLE": True, "ESP_TASK_WDT_EN": True,
                "ESP_TASK_WDT_INIT": True, "ESP_TASK_WDT_PANIC": True, "ESP_INT_WDT": True,
                "GPIO_CTRL_FUNC_IN_IRAM": True, "ESP_TIMER_SUPPORTS_ISR_DISPATCH_METHOD": True,
                "HTTPD_MAX_REQ_HDR_LEN": 2048}
    for key, value in required.items():
        require(config.get(key) == value, "Unexpected build setting: " + key)
    require(not config.get("PM_ENABLE", False), "Power management unexpectedly enabled")
    image = (BUILD / "unitree_bat_rc.bin").read_bytes()
    require(288 <= len(image) <= min(p.size for p in slots), "Image does not fit both slots")
    require(image[0] == 0xe9 and struct.unpack_from("<H", image, 12)[0] == 5 and image[23] == 1,
            "Expected an ESP32-C3 image with appended hash")
    require(image[80:112].split(b"\0", 1)[0] == b"unitree_bat_rc", "Unexpected project name")
    require(hashlib.sha256(image[:-32]).digest() == image[-32:], "Application SHA-256 does not match")
    artifacts = {}
    for name in ("unitree_bat_rc.bin", "bootloader/bootloader.bin", "partition_table/partition-table.bin"):
        content = (BUILD / name).read_bytes()
        artifacts[name] = {"bytes": len(content), "sha256": hashlib.sha256(content).hexdigest()}
    require(artifacts["bootloader/bootloader.bin"]["bytes"] <= 0x8000, "Bootloader overlaps partition table")
    report = {"recorded_at": datetime.now(ZoneInfo("Asia/Shanghai")).isoformat(), "timezone": "Asia/Shanghai",
              "source_head": git("rev-parse", "HEAD"), "sdk_commit": SDK_COMMIT,
              "scope": "Offline build/configuration verification; no physical hardware validation",
              "target": "esp32c3", "version": image[48:80].split(b"\0", 1)[0].decode("ascii"),
              "artifacts": artifacts, "required_settings": required,
              "partitions": [{"name": p.name, "offset": p.offset, "bytes": p.size} for p in partitions],
              "ota_slot_bytes": min(p.size for p in slots), "ota_slot_free_bytes": min(p.size for p in slots) - len(image),
              "hardware_validation_pending": True}
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"PASS: image {len(image)} bytes, each OTA slot {report['ota_slot_bytes']} bytes, free {report['ota_slot_free_bytes']} bytes")
    print("PASS: SDK, target, partition CSV/binary, image SHA-256 and required safety build settings")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
