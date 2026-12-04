"""Package split images, an app-only update and a factory image from an ESP-IDF build."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import zipfile


ROOT = Path(__file__).resolve().parents[1]
TARGETS = {"esp32c5": 0x2000, "esp32c6": 0x0, "esp32h2": 0x0,
           "esp32h21": 0x0, "esp32h4": 0x2000, "esp32s31": 0x2000}
PROJECT = "ckl_haier_zigbee"


def json_bytes(value):
    return (json.dumps(value, indent=2, sort_keys=True) + "\n").encode()


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def merge_flash_images(images):
    """Lay out flash segments from address zero, preserving the built image headers."""
    merged = bytearray()
    for offset, data in sorted(images.items()):
        if offset < len(merged):
            raise ValueError("Overlapping flash images")
        merged.extend(b"\xff" * (offset - len(merged)))
        merged.extend(data)
    return bytes(merged)


def write_asset(path, data):
    path.write_bytes(data)
    path.with_suffix(f"{path.suffix}.sha256").write_text(f"{sha256(data)}  {path.name}\n")


def read_build_file(build_dir, name):
    path = (build_dir / name).resolve()
    if not path.is_relative_to(build_dir):
        raise ValueError(f"Build file escapes build directory: {name}")
    return path.read_bytes()


def check_partition_table(data):
    # Match partitions.csv, including flags and the ESP-IDF partition-table MD5.
    partitions = [(1, 2, 0x9000, 0x10000, b"nvs"),
                  (1, 1, 0x19000, 0x1000, b"phy_init"),
                  (0, 0, 0x20000, 0x1E0000, b"factory")]
    expected = b"".join(struct.pack("<HBBII16sI", 0x50AA, kind, subtype, offset, size, name, 0)
                        for kind, subtype, offset, size, name in partitions)
    expected += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(expected, usedforsecurity=False).digest()
    if data != expected.ljust(0xC00, b"\xff"):
        raise ValueError("Unexpected partition table; review persistent-data safety before packaging")


def license_files(root, description):
    """Preserve notices from ESP-IDF and its selected external components."""
    idf = Path(description["idf_path"]).resolve()
    files = {"licenses/esp-idf/LICENSE": (idf / "LICENSE").read_bytes()}
    for directory in description["build_component_paths"]:
        if not directory:
            continue
        component = Path(directory).resolve()
        if component.is_relative_to(idf):
            base, prefix = idf, "licenses/esp-idf"
        elif component.is_relative_to(root / "managed_components"):
            base, prefix = root, "licenses"
        else:
            continue
        for path in component.rglob("*"):
            if path.is_file() and re.fullmatch(r"(?:licen[sc]e|copying|notice)(?:[._-].*)?", path.name.lower()):
                files[f"{prefix}/{path.relative_to(base).as_posix()}"] = path.read_bytes()
    zigbee_license = "licenses/managed_components/espressif__esp-zigbee-lib/LICENSE"
    if zigbee_license not in files:
        raise ValueError("Missing esp-zigbee-lib license; build with the pinned dependencies first")
    return files


def package(build_dir, output_dir, root=ROOT):
    root, build_dir = root.resolve(), build_dir.resolve()
    version = (root / "VERSION").read_text().strip()
    number = r"(?:0|[1-9][0-9]*)"
    identifier = rf"(?:{number}|[0-9]*[A-Za-z-][0-9A-Za-z-]*)"
    if len(version) > 31 or not re.fullmatch(rf"{number}\.{number}\.{number}(?:-{identifier}(?:\.{identifier})*)?", version):
        raise ValueError("VERSION must contain a semantic version")
    description = json.loads((build_dir / "project_description.json").read_text())
    target = description["target"]
    if target not in TARGETS:
        raise ValueError(f"Unsupported target: {target}")
    if description["project_name"] != PROJECT or description["project_version"] != version:
        raise ValueError("Build project/version does not match this release; rebuild first")
    if Path(description["project_path"]).resolve() != root:
        raise ValueError("Build belongs to another source directory")
    flash = json.loads((build_dir / "flasher_args.json").read_text())
    if flash["extra_esptool_args"]["chip"] != target:
        raise ValueError("Flashing target does not match build target")
    options = flash["write_flash_args"]
    # esptool 5 / IDF 6 use hyphens; retain support for older underscore flags.
    if (len(options) != 6 or {flag.replace("_", "-") for flag in options[::2]}
            != {"--flash-mode", "--flash-size", "--flash-freq"}
            or any(not re.fullmatch(r"[A-Za-z0-9]+", value) for value in options[1::2])):
        raise ValueError("Unexpected flash options; erase/encryption/custom flags are not supported")
    # Distribute only firmware segments. The factory image pads the gaps with
    # erased bytes, so it is suitable for blank modules rather than updates.
    expected = {
        TARGETS[target]: "bootloader/bootloader.bin",
        0x8000: "partition_table/partition-table.bin",
        0x20000: f"{PROJECT}.bin",
    }
    actual = {int(offset, 0): name for offset, name in flash["flash_files"].items()}
    if actual != expected or len(flash["flash_files"]) != len(expected):
        raise ValueError("Unexpected flash layout; review persistent-data safety before packaging")
    files = {name: read_build_file(build_dir, name) for name in expected.values()}
    check_partition_table(files["partition_table/partition-table.bin"])
    for offset, name in expected.items():
        limit = 0x8000 if offset < 0x8000 else 0x9000 if offset == 0x8000 else 0x200000
        if not files[name] or offset + len(files[name]) > limit:
            raise ValueError(f"Empty or oversized flash image: {name}")
    factory = merge_flash_images({offset: files[name] for offset, name in expected.items()})
    files[f"{PROJECT}.elf"] = read_build_file(build_dir, description["app_elf"])
    files.update(license_files(root, description))
    for name in ["VERSION", "LICENSE", "THIRD_PARTY.md", "README.md", "CHANGELOG.md",
                 "docs/getting-started.md", "docs/zigbee.md", "docs/parity.md",
                 "docs/releasing.md", "docs/flashing.md",
                 "zigbee2mqtt/ckl-haier.mjs", "partitions.csv", "sdkconfig.defaults",
                 "CMakePresets.json"]:
        files[name] = (root / name).read_bytes()
    # Profiles resolve a target-specific lock; manual builds may use the source lock.
    files["dependencies.lock"] = (read_build_file(build_dir, "dependencies.lock")
                                  if (build_dir / "dependencies.lock").exists()
                                  else (root / "dependencies.lock").read_bytes())
    files["licenses/HaierProtocol/LICENSE"] = (root / "components/haier_protocol/upstream/LICENSE").read_bytes()
    # Generate relocatable arguments; never copy absolute paths from build metadata.
    arguments = " ".join(options) + "\n"
    arguments += "".join(f"{offset:#x} {name}\n" for offset, name in sorted(expected.items()))
    files["flash_args"] = arguments.encode()
    revision = subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"], text=True).strip()
    dirty = bool(subprocess.check_output(["git", "-C", str(root), "status", "--porcelain"], text=True).strip())
    files["manifest.json"] = json_bytes({
        "version": version, "target": target, "project": PROJECT,
        "source_revision": revision, "source_dirty": dirty,
        "idf_revision": description["git_revision"],
        "flash_files": {f"{offset:#x}": name for offset, name in sorted(expected.items())},
        "sha256": {name: sha256(data) for name, data in sorted(files.items())},
    })
    files["SHA256SUMS"] = "".join(f"{sha256(data)}  {name}\n" for name, data in sorted(files.items())).encode()
    output_dir.mkdir(parents=True, exist_ok=True)
    archive = output_dir / f"ckl-haier-zigbee-{version}-{target}.zip"
    # Fixed timestamps and ordering make packaging identical inputs deterministic.
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as bundle:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            bundle.writestr(info, data)
    archive.with_suffix(".zip.sha256").write_text(f"{sha256(archive.read_bytes())}  {archive.name}\n")
    # App-only updates never touch the bootloader, partition table or saved data.
    write_asset(output_dir / f"{archive.stem}-app.bin", files[f"{PROJECT}.bin"])
    write_asset(output_dir / f"{archive.stem}-factory.bin", factory)
    return archive


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--output-dir", default=ROOT / "dist", type=Path)
    args = parser.parse_args()
    try:
        archive = package(args.build_dir, args.output_dir)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Release packaging failed: {error}\n")
    print(archive)


if __name__ == "__main__":
    main()
