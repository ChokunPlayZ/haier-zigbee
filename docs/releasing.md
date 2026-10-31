# Build and package firmware

Use ESP-IDF **6.1** and CMake **3.22+**. The native Zigbee profiles are
`esp32c5`, `esp32c6`, `esp32h2`, `esp32h21`, `esp32h4` and `esp32s31`;
the last three are **preview hardware**. See the [build instructions](../README.md#build-and-flash)
for SDK limitations. Build each chip separately, even when the application code
and shared defaults are identical.

1. Check `VERSION` and `CHANGELOG.md`. For a release, use a clean source checkout
   and ensure any release tag matches `v$(cat VERSION)`.
2. Run the [host, converter and Python tests](../README.md#tests). CI also checks
   that the build profiles, firmware matrix and packager cover the same targets.
3. Build and package all six profiles from the repository root:

   ```sh
   . "$IDF_PATH/export.sh"
   for target in esp32c5 esp32c6 esp32h2 esp32h21 esp32h4 esp32s31; do
       cmake --preset "$target" || break
       cmake --build --preset "$target" || break
       python3 tools/package_release.py --build-dir "build-idf6.1/$target" --output-dir dist || break
   done
   ```

   For release builds, start with new profile build directories so a local
   `menuconfig` change cannot override the checked-in defaults. Never reuse a
   build directory for a different chip. Each profile seeds its own dependency
   lock from the checked-in lock without changing the source copy.
4. Verify that `dist/` contains a `.zip` and matching `.zip.sha256` for **each**
   target and version. Check each archive's `manifest.json`, checksums, notices
   and target-specific `flash_args`; do not mix binaries between targets.
5. Follow [the flashing checklist](flashing.md) for bench validation. Record which
   chips, board revisions, AC protocols and coordinators were actually tested.
   Successful builds and mock tests are not hardware qualification.

The packager preserves the split-image layout: no NVS/PHY data image or merged
full-flash image is distributed. Publish only the intended version's archives
and checksums, and retain the experimental/hardware-validation warnings.
