"""Package an already built and verified HW678 release. Requires Python 3.9+."""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import re
import struct
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo


def digest(data):
    return hashlib.sha256(data).hexdigest()


def zip_bytes(files):
    buf = io.BytesIO()
    with ZipFile(buf, "w") as output:
        for name, data in sorted(files.items()):
            item = ZipInfo(name, (2020, 1, 1, 0, 0, 0))
            item.external_attr = 0o100644 << 16
            output.writestr(item, data, compress_type=ZIP_DEFLATED)
    return buf.getvalue()


def sums(files):
    return "".join(f"{digest(data)}  {name}\n" for name, data in sorted(files.items())).encode()


def sources(sketch):
    names = ["S3Workbench.ino", "index.html", "sketch.yaml", "LICENSE", "README.md",
             "RELEASE-NOTES.md", "THIRD-PARTY.md", "examples/README.md",
             "tools/Build-Standalone.ps1", "tools/Embed-Page.ps1", "tools/INSTALL-KIT.md", "tools/package_release.py"]
    for pattern in ("*.cpp", "*.h", "examples/*.s3bench", "licenses/*"):
        names.extend(p.relative_to(sketch).as_posix() for p in sketch.glob(pattern) if p.is_file())
    return {"S3Workbench/" + name: (sketch / name).read_bytes() for name in names}


def core_sources(platform, libs, license_text):
    files = {"LICENSE.md": license_text}
    targets = [platform / "cores/esp32", platform / "variants/esp32s3"]
    for lib in libs:
        folder = platform / "libraries" / lib
        targets.append(folder / "src")
        for file in folder.iterdir():
            if file.is_file():
                files[file.relative_to(platform).as_posix()] = file.read_bytes()
    for folder in targets:
        if not folder.is_dir():
            raise ValueError(f"Missing board package source {folder}")
        for file in folder.rglob("*"):
            if file.is_file():
                files[file.relative_to(platform).as_posix()] = file.read_bytes()
    for name in ("boards.txt", "platform.txt", "programmers.txt", "tools/partitions/app3M_fat9M_16MB.csv"):
        files[name] = (platform / name).read_bytes()
    return zip_bytes(files)


def package(args):
    sketch = Path(__file__).resolve().parents[1]
    src = sources(sketch)
    html = src["S3Workbench/index.html"]
    embedded = bytes(int(n, 16) for n in re.findall(rb"0x([0-9A-F]{2})", src["S3Workbench/WebPage.h"]))
    if gzip.decompress(embedded) != html:
        raise ValueError("Regenerate WebPage.h from index.html before packaging")
    root = f"S3Workbench-HW678-{args.version}"
    intro = (f"# S3 Workbench {args.version}\n\n"
             "Use an HW678 ESP32-S3-N16R8 as a phone-operated bench. Drive a stepper, command GPIO and PWM, "
             "run ladder logic, and capture the result on a second pin. The board hosts the workbench over Wi-Fi.\n\n"
             "For a first run, connect GPIO4 to GPIO5 and try an included bench project. For a motor, connect STEP and DIR "
             "to a compatible external driver that accepts 3.3 V signals. The driver supplies the motor current.\n\n"
             "[Build and board setup](S3Workbench/README.md#build) · [Connect](S3Workbench/README.md#connect) · "
             "[Try stepper positioning](S3Workbench/examples/README.md#try-stepper-positioning) · "
             "[Release notes](S3Workbench/RELEASE-NOTES.md) · [MPL-2.0](LICENSE)\n").encode()
    repo = {**src, "LICENSE": src["S3Workbench/LICENSE"], "README.md": intro,
            ".gitignore": b"**/build/\n*.elf\n*.map\n__pycache__/\n"}
    kit = {**src, "LICENSE": src["S3Workbench/LICENSE"],
           "S3Workbench_Standalone/S3Workbench_Standalone.ino": args.standalone.read_bytes()}
    board = args.platform
    if json.loads((board / "package.json").read_text(encoding="utf8"))["version"] != "3.3.7":
        raise ValueError("Use Arduino-ESP32 3.3.7")
    merged = (args.build / "S3Workbench.ino.merged.bin").read_bytes()
    parts = [
        (0, "bootloader.bin", args.build / "S3Workbench.ino.bootloader.bin"),
        (0x8000, "partitions.bin", args.build / "S3Workbench.ino.partitions.bin"),
        (0xe000, "boot_app0.bin", board / "tools/partitions/boot_app0.bin"),
        (0x10000, "S3Workbench.ino.bin", args.build / "S3Workbench.ino.bin"),
    ]
    manifest = []
    for offset, name, file in parts:
        data = file.read_bytes()
        if not data or merged[offset:offset + len(data)] != data:
            raise ValueError(f"Image or flash offset mismatch: {name}")
        kit["firmware/" + name] = data
        manifest.append(dict(path="firmware/" + name, address=hex(offset), bytes=len(data), sha256=digest(data)))
    app = kit["firmware/S3Workbench.ino.bin"]
    if digest(app) != args.sha256.lower() or embedded not in app:
        raise ValueError("Application hash or embedded UI disagrees with the release build")
    table = kit["firmware/partitions.bin"]
    entries = [struct.unpack_from("<HBBII16sI", table, off) for off in range(0, len(table)-31, 32)]
    if not any(magic == 0x50aa and name.rstrip(b"\0") == b"app0" and addr == 0x10000 and
               size == 0x300000 and len(app) <= size for magic, _, _, addr, size, name, _ in entries):
        raise ValueError("Unexpected HW678 partition layout")
    firmware = dict(release=args.version, board="HW678 V0.0.0 / ESP32-S3-N16R8", arduino_esp32="3.3.7",
                    fqbn=(sketch / "sketch.yaml").read_text().strip().split(" ", 1)[1], images=manifest)
    kit["firmware/manifest.json"] = (json.dumps(firmware, indent=2)+"\n").encode()
    kit["dependencies/Arduino-ESP32-sources.zip"] = core_sources(board, args.libraries, src["S3Workbench/licenses/Arduino-ESP32-LGPL-2.1.md"])
    kit["README.md"] = intro + (sketch / "tools/INSTALL-KIT.md").read_bytes()
    kit["SHA256SUMS.txt"] = sums(kit)
    args.output.mkdir(parents=True, exist_ok=True)
    assets = {root+".zip": zip_bytes(kit), root+"-source.zip": zip_bytes(repo)}
    for name, data in assets.items():
        (args.output / name).write_bytes(data)
    (args.output / "SHA256SUMS.txt").write_bytes(sums(assets))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "platform", "standalone", "output"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--libraries", nargs="+", required=True, help="Names of Arduino libraries linked by the build")
    parser.add_argument("--version", required=True)
    parser.add_argument("--sha256", required=True, help="Verified application image SHA-256")
    package(parser.parse_args())
