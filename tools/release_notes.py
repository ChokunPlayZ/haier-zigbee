"""Validate release assets and generate the managed firmware section of a release."""

import argparse
import json
from pathlib import Path
from urllib.parse import quote
import zipfile

from tools.package_release import PROJECT, ROOT, TARGETS, merge_flash_images, sha256


PREVIEW_TARGETS = {"esp32h21", "esp32h4", "esp32s31"}
START = "<!-- firmware-assets:start -->"
END = "<!-- firmware-assets:end -->"


def render(assets_dir, repository_url, tag, root=ROOT):
    version = (root / "VERSION").read_text().strip()
    if tag != f"v{version}":
        raise ValueError("Release tag must match v$(cat VERSION)")
    repository_url = repository_url.rstrip("/")
    download_url = f"{repository_url}/releases/download/{quote(tag, safe='')}"
    docs_url = f"{repository_url}/blob/{quote(tag, safe='')}/docs/flashing.md"
    rows, expected_assets, revisions = [], set(), set()
    for target, bootloader_offset in TARGETS.items():
        stem = f"ckl-haier-zigbee-{version}-{target}"
        archive, application, factory = f"{stem}.zip", f"{stem}-app.bin", f"{stem}-factory.bin"
        for name in (archive, application, factory):
            checksum = f"{name}.sha256"
            expected_assets.update((name, checksum))
            data = (assets_dir / name).read_bytes()
            if (assets_dir / checksum).read_text() != f"{sha256(data)}  {name}\n":
                raise ValueError(f"Checksum mismatch: {name}")
        with zipfile.ZipFile(assets_dir / archive) as bundle:
            manifest = json.loads(bundle.read("manifest.json"))
            if (manifest["version"] != version or manifest["target"] != target
                    or manifest["project"] != PROJECT or manifest["source_dirty"] is not False):
                raise ValueError(f"Not a clean release build: {archive}")
            expected_flash = {
                bootloader_offset: "bootloader/bootloader.bin",
                0x8000: "partition_table/partition-table.bin",
                0x20000: f"{PROJECT}.bin",
            }
            if manifest["flash_files"] != {f"{offset:#x}": name for offset, name in expected_flash.items()}:
                raise ValueError(f"Unexpected flash layout: {archive}")
            flash_images = {offset: bundle.read(name) for offset, name in expected_flash.items()}
            data = (assets_dir / application).read_bytes()
            if (data != flash_images[0x20000]
                    or sha256(data) != manifest["sha256"][f"{PROJECT}.bin"]):
                raise ValueError(f"Application does not match bundle: {application}")
            if (assets_dir / factory).read_bytes() != merge_flash_images(flash_images):
                raise ValueError(f"Factory image does not match bundle: {factory}")
            revisions.add(manifest["source_revision"])
        chip = f"ESP32-{target[5:].upper()}"
        status = "Preview" if target in PREVIEW_TARGETS else "Supported"
        rows.append(
            f"| {chip} | {status} | [Factory .bin]({download_url}/{factory}) | "
            f"[App .bin]({download_url}/{application}) | [Bundle .zip]({download_url}/{archive}) | "
            f"[Factory]({download_url}/{factory}.sha256) · [App]({download_url}/{application}.sha256) · "
            f"[Bundle]({download_url}/{archive}.sha256) |")
    if len(revisions) != 1:
        raise ValueError("Release bundles come from different source revisions")
    if {path.name for path in assets_dir.iterdir()} != expected_assets:
        raise ValueError("Unexpected release assets; publish only this version's six targets")

    return "\n".join([
        START,
        "## Firmware downloads",
        "",
        "**Experimental firmware:** builds are not hardware qualification. Choose the exact MCU; "
        "H21, H4 and S31 are preview targets. At least 2 MB flash is required.",
        "",
        "| MCU | Status | First install (`0x0`) | Update (`0x20000`) | Split bundle | SHA-256 |",
        "| --- | --- | --- | --- | --- | --- |",
        *rows,
        "",
        "### Flash a blank module",
        "",
        "Download the matching **Factory .bin** and verify its SHA-256 checksum. Disconnect the "
        "adapter from the AC and connect the board's native USB port. In the "
        "[ESP flash tool](https://t.ckl.moe/esp-flasher), select the factory image as a single file "
        "at **`0x0`**, keep the image's flash settings, and leave full-chip erase unchecked. "
        "Use this image on blank modules. It overwrites saved settings and Zigbee pairing "
        "on an existing installation.",
        "",
        "With esptool (replace target, port and filename):",
        "",
        "```sh",
        f"python -m esptool --chip esp32c6 --port PORT --no-stub write-flash 0x0 "
        f"ckl-haier-zigbee-{version}-esp32c6-factory.bin",
        "```",
        "",
        "### Update without losing configuration",
        "",
        "For an existing installation of this project with the **same partition layout**:",
        "",
        "1. Record `config` and `zigbee status` in the USB console; back up flash if the settings "
        "are important. Download the matching **App .bin** and verify its SHA-256 checksum.",
        "2. Disconnect the adapter from the AC, close serial monitors, and connect the board's "
        "**native USB** port to your computer. The AC's USB-shaped connector is **not USB**.",
        "3. Open the [ESP flash tool](https://t.ckl.moe/esp-flasher) in desktop Chrome/Edge, "
        "connect to the correct MCU, select the app image, and set its address to **`0x20000`** "
        "(not `0x0`). Flash **only that file**; expand **Flash Options**, uncheck "
        "**Erase entire flash before writing**, and "
        "do not click **Erase Flash**. If the tool cannot detect/support your exact chip or "
        "revision, use esptool below instead; never force a different target.",
        "4. Reboot and check `version`, `config` and `zigbee status`. With the unchanged layout, "
        "this leaves NVS/PHY data, model, UART/protocol settings and Zigbee pairing intact. "
        "Do not run `zigbee reset YES` or erase flash during a routine update.",
        "",
        "CLI alternative (ESP-IDF 6.1 environment or `esptool==5.4.0`; replace target, port and filename):",
        "",
        "```sh",
        f"python -m esptool --chip esp32c6 --port PORT --no-stub write-flash 0x20000 "
        f"ckl-haier-zigbee-{version}-esp32c6-app.bin",
        "```",
        "",
        "The split bundle supports a full firmware refresh using its target-specific "
        "`flash_args`. It also contains the Zigbee2MQTT converter, licenses, debug ELF and documentation. "
        f"See the [flashing guide]({docs_url}) for offsets, backups and compatibility checks. "
        "Layout changes, firmware from another project and downgrades need a separate migration plan; "
        "configuration compatibility is not guaranteed. OTA updates are not implemented.",
        END,
        "",
    ])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--assets-dir", required=True, type=Path)
    parser.add_argument("--repository-url", required=True)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        args.output.write_text(render(args.assets_dir, args.repository_url, args.tag))
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Release notes failed: {error}\n")


if __name__ == "__main__":
    main()
