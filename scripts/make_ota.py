#!/usr/bin/env python3
"""Build a Zigbee OTA (.zigbee) image from PlatformIO's firmware.bin.

Reads OTA_UPGRADE_MANUFACTURER, OTA_UPGRADE_IMAGE_TYPE, and
OTA_UPGRADE_RUNNING_FILE_VERSION from include/zigbee_bridge.h.
"""

import pathlib
import re
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
HEADER = ROOT / "include" / "zigbee_bridge.h"
BIN_PATH = ROOT / ".pio" / "build" / "m5stack-unitc6l" / "firmware.bin"

OTA_FILE_ID = 0x0BEEF11E
OTA_HEADER_VERSION = 0x0100
OTA_HEADER_LENGTH = 56
OTA_FIELD_CONTROL = 0x0000
OTA_ZIGBEE_STACK_VERSION = 0x0002
OTA_SUBELEMENT_TAG_UPGRADE_IMAGE = 0x0000


def parse_define(text: str, name: str) -> int:
    m = re.search(rf"#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)", text)
    if not m:
        raise RuntimeError(f"Could not find #define {name} in {HEADER}")
    return int(m.group(1), 0)


def main() -> None:
    if not BIN_PATH.exists():
        print(f"Error: {BIN_PATH} not found. Run 'pio run' first.", file=sys.stderr)
        sys.exit(1)

    hdr_text = HEADER.read_text()
    manuf_id = parse_define(hdr_text, "OTA_UPGRADE_MANUFACTURER")
    image_type = parse_define(hdr_text, "OTA_UPGRADE_IMAGE_TYPE")
    file_version = parse_define(hdr_text, "OTA_UPGRADE_RUNNING_FILE_VERSION")

    payload = BIN_PATH.read_bytes()
    subelement = struct.pack("<HI", OTA_SUBELEMENT_TAG_UPGRADE_IMAGE, len(payload)) + payload
    total_size = OTA_HEADER_LENGTH + len(subelement)
    header_str = b"Zehnder ComfoFan-S C6L".ljust(32, b"\x00")[:32]

    ota_header = struct.pack(
        "<IHHHHHIH32sI",
        OTA_FILE_ID,
        OTA_HEADER_VERSION,
        OTA_HEADER_LENGTH,
        OTA_FIELD_CONTROL,
        manuf_id,
        image_type,
        file_version,
        OTA_ZIGBEE_STACK_VERSION,
        header_str,
        total_size,
    )
    assert len(ota_header) == OTA_HEADER_LENGTH

    out_name = f"{manuf_id:04X}-{image_type:04X}-{file_version:08X}-comfofan-c6l.zigbee"
    out_path = BIN_PATH.parent / out_name
    out_path.write_bytes(ota_header + subelement)
    print(f"Created Zigbee OTA image: {out_path} ({total_size} bytes)")
    print(f"  Manufacturer: 0x{manuf_id:04X} | Image Type: 0x{image_type:04X} | Version: 0x{file_version:08X}")


if __name__ == "__main__":
    main()
