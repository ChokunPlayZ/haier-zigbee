"""Check that local profiles, CI and release packaging support the same chips."""

import importlib.util
import json
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
TARGETS = {"esp32c5", "esp32c6", "esp32h2", "esp32h21", "esp32h4", "esp32s31"}


class BuildProfileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.presets = json.loads((ROOT / "CMakePresets.json").read_text())

    def test_configure_profiles(self):
        profiles = {preset["name"]: preset for preset in self.presets["configurePresets"]}
        self.assertEqual({name for name, preset in profiles.items() if not preset.get("hidden")}, TARGETS)
        base = profiles["idf-base"]
        self.assertTrue(base["hidden"])
        self.assertEqual(base["generator"], "Ninja")
        self.assertEqual(base["binaryDir"], "${sourceDir}/build-idf6.1/${presetName}")
        self.assertEqual(base["cacheVariables"], {
            "IDF_TARGET": "${presetName}",
            "SDKCONFIG": "${sourceDir}/build-idf6.1/${presetName}/sdkconfig",
            "SDKCONFIG_DEFAULTS": "${sourceDir}/sdkconfig.defaults",
            "DEPENDENCIES_LOCK": "${sourceDir}/build-idf6.1/${presetName}/dependencies.lock",
        })
        self.assertEqual(base["environment"]["IDF_TARGET"], "${presetName}")
        for target in TARGETS:
            with self.subTest(target=target):
                self.assertEqual(profiles[target]["inherits"], "idf-base")
                self.assertEqual("preview" in profiles[target]["displayName"],
                                 target in {"esp32h21", "esp32h4", "esp32s31"})

    def test_build_profiles(self):
        profiles = {preset["name"]: preset["configurePreset"] for preset in self.presets["buildPresets"]}
        self.assertEqual(profiles, {target: target for target in TARGETS})

    def test_component_manager_uses_profile_lock(self):
        cmake = (ROOT / "CMakeLists.txt").read_text()
        include = cmake.index("include($ENV{IDF_PATH}/tools/cmake/project.cmake)")
        lock = cmake.index('idf_build_set_property(DEPENDENCIES_LOCK "${DEPENDENCIES_LOCK}")')
        project = cmake.index("project(ckl_haier_zigbee)")
        self.assertLess(include, lock)
        self.assertLess(lock, project)

    def test_ci_uses_profiles_for_all_targets(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        matrix = re.search(r"^\s+target: \[([^\]]+)\]$", workflow, re.MULTILINE)
        self.assertIsNotNone(matrix)
        self.assertEqual({target.strip() for target in matrix[1].split(",")}, TARGETS)
        self.assertIn('cmake --preset "$TARGET"', workflow)
        self.assertIn('cmake --build --preset "$TARGET"', workflow)
        self.assertIn('--build-dir "build-idf6.1/$TARGET"', workflow)

    def test_container_trusts_checkout_before_build_and_packaging(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        firmware = workflow.split("  firmware:\n", 1)[1].split("\n  release:\n", 1)[0]
        trust = 'git config --global --add safe.directory "$GITHUB_WORKSPACE"'
        self.assertIn(trust, firmware)
        self.assertLess(firmware.index("uses: actions/checkout@v4"), firmware.index(trust))
        self.assertLess(firmware.index(trust), firmware.index('cmake --preset "$TARGET"'))
        self.assertLess(firmware.index(trust), firmware.index("python3 tools/package_release.py"))

    def test_release_publishing_is_gated_and_uploads_images(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        self.assertIn("types: [published]", workflow)
        self.assertIn("if: github.ref_type == 'tag' && startsWith(github.ref_name, 'v')", workflow)
        self.assertIn("needs: [tests, firmware]", workflow)
        self.assertIn("      contents: write", workflow)
        self.assertIn("            dist/*.bin", workflow)
        self.assertIn("merge-multiple: true", workflow)
        self.assertIn("python3 -m tools.release_notes", workflow)
        self.assertIn("node --test tests/test_publish_release.cjs", workflow)

    def test_idf_version_pins(self):
        manifest = (ROOT / "main/idf_component.yml").read_text()
        self.assertIn('idf: ">=6.1.0,<6.2"', manifest)
        self.assertIn('espressif/esp-zigbee-lib: "==2.0.5"', manifest)
        self.assertIn("    container: espressif/idf:v6.1\n", (ROOT / ".github/workflows/ci.yml").read_text())
        self.assertIn("    version: 6.1.0\n", (ROOT / "dependencies.lock").read_text())
        self.assertEqual(self.presets["cmakeMinimumRequired"], {"major": 3, "minor": 22, "patch": 0})

    def test_documented_idf_action_selects_profile_and_build_directory(self):
        readme = (ROOT / "README.md").read_text()
        self.assertIn("idf.py --preset esp32c6 -B build-idf6.1/esp32c6", readme)

    def test_release_targets_and_bootloader_offsets(self):
        spec = importlib.util.spec_from_file_location("package_release", ROOT / "tools/package_release.py")
        release = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(release)
        self.assertEqual(release.TARGETS, {
            "esp32c5": 0x2000, "esp32c6": 0x0, "esp32h2": 0x0,
            "esp32h21": 0x0, "esp32h4": 0x2000, "esp32s31": 0x2000,
        })


if __name__ == "__main__":
    unittest.main()
