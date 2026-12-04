"""Release bundle tests use synthetic builds; no ESP-IDF or hardware needed."""

import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from tools import release_notes


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("package_release", ROOT / "tools/package_release.py")
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        scratch = ROOT / "build-release-tests"
        scratch.mkdir(exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=scratch)
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "source"
        self.build = self.root / "build"
        self.output = self.root / "dist"
        for name in ["VERSION", "LICENSE", "THIRD_PARTY.md", "README.md", "CHANGELOG.md",
                     "docs/getting-started.md", "docs/zigbee.md", "docs/parity.md",
                     "docs/releasing.md", "docs/flashing.md",
                      "zigbee2mqtt/ckl-haier.mjs", "partitions.csv", "sdkconfig.defaults", "dependencies.lock",
                      "CMakePresets.json",
                     "components/haier_protocol/upstream/LICENSE"]:
            self.write(self.root / name, (ROOT / name).read_bytes())
        self.idf = Path(self.temp.name) / "idf"
        self.write(self.idf / "LICENSE", b"ESP-IDF license")
        self.write(self.idf / "components/newlib/COPYING", b"newlib notice")
        self.write(self.idf / "components/newlib/LICENSE-MIT", b"additional notice")
        self.zigbee = self.root / "managed_components/espressif__esp-zigbee-lib"
        self.write(self.zigbee / "LICENSE", b"Zigbee license")
        self.description = {
            "project_name": release.PROJECT,
            "project_version": (self.root / "VERSION").read_text().strip(),
            "project_path": str(self.root), "target": "esp32c5",
            "app_elf": f"{release.PROJECT}.elf", "idf_path": str(self.idf),
            "git_revision": "v6.1",
            "build_component_paths": [str(self.idf / "components/newlib"), str(self.zigbee), ""],
        }
        self.flash = {
            "extra_esptool_args": {"chip": "esp32c5"},
            "write_flash_args": ["--flash_mode", "dio", "--flash_size", "2MB", "--flash_freq", "80m"],
            "flash_files": {"0x2000": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                            "0x20000": f"{release.PROJECT}.bin"},
        }
        for name in [*self.flash["flash_files"].values(), self.description["app_elf"]]:
            self.write(self.build / name, b"synthetic build: " + name.encode())
        table = b"".join(struct.pack("<HBBII16sI", *entry) for entry in [
            (0x50AA, 1, 2, 0x9000, 0x10000, b"nvs", 0),
            (0x50AA, 1, 1, 0x19000, 0x1000, b"phy_init", 0),
            (0x50AA, 0, 0, 0x20000, 0x1E0000, b"factory", 0),
        ])
        table += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(table, usedforsecurity=False).digest()
        self.write(self.build / "partition_table/partition-table.bin", table.ljust(0xC00, b"\xff"))
        mock = patch.object(release.subprocess, "check_output", side_effect=lambda args, **kwargs:
                            "a" * 40 + "\n" if "rev-parse" in args else "")
        mock.start()
        self.addCleanup(mock.stop)

    @staticmethod
    def write(path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def package(self):
        self.write(self.build / "project_description.json", release.json_bytes(self.description))
        self.write(self.build / "flasher_args.json", release.json_bytes(self.flash))
        return release.package(self.build, self.output, self.root)

    def test_all_targets_and_checksums(self):
        for target, offset in release.TARGETS.items():
            with self.subTest(target=target):
                self.description["target"] = self.flash["extra_esptool_args"]["chip"] = target
                self.flash["flash_files"] = {
                    f"{offset:#x}": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                    "0x20000": f"{release.PROJECT}.bin",
                }
                archive = self.package()
                self.assertIn(target, archive.name)
                self.assertEqual(archive.with_suffix(".zip.sha256").read_text(),
                                 f"{release.sha256(archive.read_bytes())}  {archive.name}\n")
                application = archive.with_name(f"{archive.stem}-app.bin")
                self.assertEqual(application.read_bytes(), (self.build / f"{release.PROJECT}.bin").read_bytes())
                self.assertEqual(application.with_suffix(".bin.sha256").read_text(),
                                 f"{release.sha256(application.read_bytes())}  {application.name}\n")
                factory = archive.with_name(f"{archive.stem}-factory.bin")
                merged = factory.read_bytes()
                self.assertEqual(factory.with_suffix(".bin.sha256").read_text(),
                                 f"{release.sha256(merged)}  {factory.name}\n")
                end = 0
                for address, name in ((offset, "bootloader/bootloader.bin"),
                                      (0x8000, "partition_table/partition-table.bin"),
                                      (0x20000, f"{release.PROJECT}.bin")):
                    data = (self.build / name).read_bytes()
                    self.assertEqual(merged[end:address], b"\xff" * (address - end))
                    end = address + len(data)
                    self.assertEqual(merged[address:end], data)
                self.assertEqual(len(merged), end)
                with zipfile.ZipFile(archive) as bundle:
                    manifest = json.loads(bundle.read("manifest.json"))
                    self.assertEqual(manifest["target"], target)
                    self.assertFalse(manifest["source_dirty"])
                    self.assertEqual(manifest["source_revision"], "a" * 40)
                    self.assertIn("licenses/esp-idf/components/newlib/COPYING", bundle.namelist())
                    self.assertIn("licenses/esp-idf/components/newlib/LICENSE-MIT", bundle.namelist())
                    self.assertIn("licenses/managed_components/espressif__esp-zigbee-lib/LICENSE", bundle.namelist())
                    self.assertIn("CMakePresets.json", bundle.namelist())
                    for line in bundle.read("SHA256SUMS").decode().splitlines():
                        digest, name = line.split("  ", 1)
                        self.assertEqual(hashlib.sha256(bundle.read(name)).hexdigest(), digest)
                    for name, digest in manifest["sha256"].items():
                        self.assertEqual(release.sha256(bundle.read(name)), digest)
                    self.assertIn(f"{offset:#x} bootloader/bootloader.bin\n", bundle.read("flash_args").decode())
                    self.assertNotIn(str(self.root).encode(), bundle.read("flash_args"))

    def test_deterministic_archive(self):
        first = self.package().read_bytes()
        self.assertEqual(self.package().read_bytes(), first)

    def test_esptool5_flash_options(self):
        self.flash["write_flash_args"] = [value.replace("_", "-") for value in self.flash["write_flash_args"]]
        with zipfile.ZipFile(self.package()) as bundle:
            self.assertIn(b"--flash-mode dio --flash-size 2MB --flash-freq 80m\n", bundle.read("flash_args"))

    def test_uses_profile_dependency_lock(self):
        lock = b"target: esp32c5\nversion: 3.0.0\n"
        self.write(self.build / "dependencies.lock", lock)
        with zipfile.ZipFile(self.package()) as bundle:
            self.assertEqual(bundle.read("dependencies.lock"), lock)

    def test_version_mismatch(self):
        self.description["project_version"] = "999.0.0"
        with self.assertRaisesRegex(ValueError, "version"):
            self.package()

    def test_invalid_versions(self):
        for version in ["../0.1.0", "01.0.0", "0.1.0-", "0.1.0-01", "0.1.0-a..b", "1.0.0-" + "x" * 32]:
            with self.subTest(version=version):
                self.write(self.root / "VERSION", version.encode())
                with self.assertRaisesRegex(ValueError, "semantic version"):
                    self.package()

    def test_marks_dirty_source(self):
        with patch.object(release.subprocess, "check_output", side_effect=["a" * 40 + "\n", " M main/main.c\n"]):
            with zipfile.ZipFile(self.package()) as bundle:
                self.assertTrue(json.loads(bundle.read("manifest.json"))["source_dirty"])

    def test_wrong_project_and_source(self):
        self.description["project_name"] = "other_project"
        with self.assertRaisesRegex(ValueError, "project/version"):
            self.package()
        self.description["project_name"] = release.PROJECT
        self.description["project_path"] = str(self.idf)
        with self.assertRaisesRegex(ValueError, "source directory"):
            self.package()

    def test_wrong_chip(self):
        self.description["target"] = "esp32c3"
        with self.assertRaisesRegex(ValueError, "Unsupported target"):
            self.package()
        self.description["target"] = "esp32h2"
        with self.assertRaisesRegex(ValueError, "Flashing target"):
            self.package()

    def test_rejects_persistent_data_images(self):
        self.flash["flash_files"]["0x9000"] = "nvs.bin"
        with self.assertRaisesRegex(ValueError, "flash layout"):
            self.package()

    def test_rejects_wrong_bootloader_offset(self):
        for target, offset in release.TARGETS.items():
            with self.subTest(target=target):
                self.description["target"] = self.flash["extra_esptool_args"]["chip"] = target
                wrong_offset = 0x0 if offset else 0x2000
                self.flash["flash_files"] = {
                    f"{wrong_offset:#x}": "bootloader/bootloader.bin",
                    "0x8000": "partition_table/partition-table.bin", "0x20000": f"{release.PROJECT}.bin",
                }
                with self.assertRaisesRegex(ValueError, "flash layout"):
                    self.package()

    def test_rejects_changed_partition_table(self):
        data = bytearray((self.build / "partition_table/partition-table.bin").read_bytes())
        data[5] ^= 1  # alter NVS offset without changing flash segment addresses
        self.write(self.build / "partition_table/partition-table.bin", data)
        with self.assertRaisesRegex(ValueError, "partition table"):
            self.package()

    def test_rejects_unsafe_flash_options(self):
        self.flash["write_flash_args"] += ["--erase-all"]
        with self.assertRaisesRegex(ValueError, "flash options"):
            self.package()

    def test_rejects_oversized_images(self):
        self.write(self.build / "bootloader/bootloader.bin", b"x" * 0x6001)
        with self.assertRaisesRegex(ValueError, "oversized"):
            self.package()

    def test_missing_binary(self):
        (self.build / f"{release.PROJECT}.bin").unlink()
        with self.assertRaises(FileNotFoundError):
            self.package()

    def test_missing_license(self):
        (self.zigbee / "LICENSE").unlink()
        with self.assertRaisesRegex(ValueError, "license"):
            self.package()

    def test_rejects_elf_outside_build(self):
        self.description["app_elf"] = "../LICENSE"
        with self.assertRaisesRegex(ValueError, "escapes"):
            self.package()

    def package_all(self):
        for target, offset in release.TARGETS.items():
            self.description["target"] = self.flash["extra_esptool_args"]["chip"] = target
            self.flash["flash_files"] = {
                f"{offset:#x}": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                "0x20000": f"{release.PROJECT}.bin",
            }
            self.package()

    def notes(self, tag=None):
        return release_notes.render(self.output, "https://github.com/example/haier-zigbee/",
                                    tag or f"v{self.description['project_version']}", self.root)

    def test_release_table_and_safe_update_instructions(self):
        self.package_all()
        notes = self.notes()
        self.assertEqual(notes.count("| Supported |"), 3)
        self.assertEqual(notes.count("| Preview |"), 3)
        for target in release.TARGETS:
            self.assertIn(f"ESP32-{target[5:].upper()}", notes)
        for asset in self.output.iterdir():
            self.assertIn(f"/releases/download/v{self.description['project_version']}/{asset.name})", notes)
        self.assertIn("https://t.ckl.moe/esp-flasher", notes)
        self.assertIn("First install (`0x0`)", notes)
        self.assertIn("--no-stub write-flash 0x0 ckl-haier", notes)
        self.assertIn("0x20000", notes)
        self.assertIn("same partition layout", notes)
        self.assertIn("do not click **Erase Flash**", notes)
        self.assertIn("--no-stub write-flash 0x20000", notes)
        self.assertIn(f"/blob/v{self.description['project_version']}/docs/flashing.md", notes)
        self.assertTrue(notes.startswith(release_notes.START))
        self.assertTrue(notes.rstrip().endswith(release_notes.END))

    def test_release_notes_require_matching_tag(self):
        with self.assertRaisesRegex(ValueError, "tag must match"):
            self.notes("v999.0.0")

    def test_release_notes_require_every_target(self):
        self.package()
        with self.assertRaises(FileNotFoundError):
            self.notes()

    def test_release_notes_reject_corrupted_assets(self):
        self.package_all()
        for suffix in (".zip", "-app.bin", "-factory.bin"):
            with self.subTest(suffix=suffix):
                asset = next(self.output.glob(f"*esp32c5{suffix}"))
                original = asset.read_bytes()
                asset.write_bytes(b"corrupt")
                with self.assertRaisesRegex(ValueError, "Checksum mismatch"):
                    self.notes()
                asset.write_bytes(original)

    def test_release_notes_reject_mismatched_application(self):
        self.package_all()
        asset = next(self.output.glob("*esp32c5-app.bin"))
        asset.write_bytes(b"different build")
        asset.with_suffix(".bin.sha256").write_text(f"{release.sha256(asset.read_bytes())}  {asset.name}\n")
        with self.assertRaisesRegex(ValueError, "does not match bundle"):
            self.notes()

    def test_release_notes_reject_factory_image_with_wrong_padding(self):
        self.package_all()
        asset = next(self.output.glob("*esp32c5-factory.bin"))
        data = bytearray(asset.read_bytes())
        data[0x9000] = 0
        asset.write_bytes(data)
        asset.with_suffix(".bin.sha256").write_text(f"{release.sha256(data)}  {asset.name}\n")
        with self.assertRaisesRegex(ValueError, "Factory image does not match bundle"):
            self.notes()

    def test_release_notes_reject_dirty_build(self):
        self.package_all()
        with patch.object(release.subprocess, "check_output", side_effect=["a" * 40 + "\n", " M README.md\n"]):
            self.package()
        with self.assertRaisesRegex(ValueError, "Not a clean release build"):
            self.notes()

    def test_release_notes_reject_mixed_source_revisions(self):
        self.package_all()
        with patch.object(release.subprocess, "check_output", side_effect=["b" * 40 + "\n", ""]):
            self.package()
        with self.assertRaisesRegex(ValueError, "different source revisions"):
            self.notes()

    def test_release_notes_reject_unexpected_assets(self):
        self.package_all()
        (self.output / "old-firmware.bin").write_bytes(b"old firmware")
        with self.assertRaisesRegex(ValueError, "Unexpected release assets"):
            self.notes()


if __name__ == "__main__":
    unittest.main()
