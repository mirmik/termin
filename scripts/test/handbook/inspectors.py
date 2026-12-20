"""Check the handbook tools for inspecting widgets, CTest manifests and render data."""

import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile

from . import ROOT
from .browser import Reader, check


def reports(reader: Reader, folder: Path) -> None:
    reader.open("building/reports/index.html")
    selector = "#ct-reports input[type=file]"
    initial = reader.js("terminCTestExample")
    reader.probe("reports", side="А")
    # Open a second copy of B in A, then swap A and B. These are real File inputs.
    for index, name in enumerate(("Полный отчёт.json", "Проверка PR.json")):
        path = folder / name
        path.write_text(json.dumps(initial[1 - index]), encoding="utf-8")
        reader.upload(selector, path, index)
        reader.wait(f"document.querySelectorAll('#ct-reports .cr-probes b')[{index}].textContent.endsWith('{name}')")
        reader.probe("reports", side="Б" if index else None)
    path = folder / "Ошибка.json"
    path.write_text("{}", encoding="utf-8")
    reader.upload(selector, path)
    reader.wait("!document.querySelector('#ct-reports [role=alert]').hidden")
    reader.probe("reports", side="Б")
    reader.click("#ct-reports .cr-head button")
    reader.probe("reports", side="А")


def shader(reader: Reader) -> int:
    reader.open("render/layout/index.html")
    result = reader.probe("shader")
    data = bytes.fromhex(result["shadow"])
    check(len(data) == 14624 and len(result["words"]) * 16 == len(data), "Incomplete shadow block")
    # ShadowBlock stores 128 float4 metadata rows. The last 16 rows are
    # int4 indices into that table. Check the UI independently of its JS.
    for row, values in enumerate(result["words"]):
        offset = row * 16
        fmt = "<4i" if offset < 16 or offset >= 14368 else "<4f"
        expected = struct.unpack_from(fmt, data, offset)
        check(tuple(values) == expected, f"shadow_block at {offset}: expected {expected}, read {values}")
    check(result["cameraOffset"] == 10256 and result["words"][10256 // 16] == [0, 1, 0, 5],
          "Wrong camera plane at offset 10256")
    check(result["words"][14368 // 16] == [0, 0, 0, 1], "Wrong first shadow indices")
    return len(data) // 4


def packet(reader: Reader, folder: Path) -> int:
    reader.open("render/packet/index.html")
    samples = reader.js("document.getElementById('tplt').samples")
    check(len(samples) == 4, "Expected four TPLT examples")
    packets = []
    for sample in samples:
        data = base64.b64decode(sample["data"], validate=True)
        check(hashlib.sha256(data).hexdigest() == sample["sha256"], f"Wrong TPLT digest for {sample['uuid']}")
        packets.append(data)
    original, copy, renamed, depth = packets
    check(original == copy and len(original) == 858, "UUID changed the serialized packet")
    check(renamed[16:24] == b"\x04\x00\x00\x00Port", "Wrong name length or data")
    check(len(original) == len(depth), "Changing the clear depth altered the packet length")
    changed = [i for i, (a, b) in enumerate(zip(original, depth, strict=True)) if a != b]
    check(changed == [439], f"Expected a single difference at byte 439, got {changed[:10]}")
    reader.probe("packet")
    file = folder / "Чужой маяк.pipeline-template"
    file.write_bytes(original)
    reader.upload("#tp-file", file)
    reader.wait("document.querySelector('#tp-info').textContent.includes('Чужой маяк')")
    reader.probe("packet-errors")
    return sum(map(len, packets))


def inspectors(reader: Reader) -> None:
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="Образцы ", dir=build) as temp:
        for width in (1340, 320):
            reader.size(width, dark=width == 320)
            reader.open("interface/style/index.html")
            states = reader.probe("theme")
            reader.open("ui/native-editor-ui-style-guide/index.html")
            points = reader.probe("widgets")
            reader.click(".em-picture")
            check(reader.js("document.querySelector('.em-read b').textContent") == "Checkbox",
                  "Expected a checkbox at the centre of the dialog")
            reports(reader, Path(temp))
            word_count = shader(reader)
            total = packet(reader, Path(temp))
            reader.verify()
            print(f"  {width}px: {states} styles, {points} widget corners, CTest comparison, "
                  f"{word_count} shader words and {total} TPLT bytes", flush=True)
