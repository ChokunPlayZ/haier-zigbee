# Build, package and publish firmware

## Automated GitHub releases

Commit the new `VERSION` and changelog before tagging. After merging the release
changes, push a tag matching `v$(cat VERSION)`:

```sh
git tag "v$(cat VERSION)"
git push origin "v$(cat VERSION)"
```

`.github/workflows/ci.yml` runs the host, converter, packaging and publishing tests,
then builds all six MCU profiles in ESP-IDF **6.1**. Only after **every** build and
test succeeds does the release job attach the assets and append a firmware table
with [web-flasher](https://t.ckl.moe/esp-flasher) and CLI instructions.
The release job alone gets `contents: write`; the normal CI jobs are read-only.
No extra release token is required; repository/org policy must allow the workflow's
`GITHUB_TOKEN` to write releases.

For each target the release contains:

- `ckl-haier-zigbee-VERSION-TARGET-factory.bin`: merged first-install image
  for blank modules, flashed at **`0x0`**.
- `ckl-haier-zigbee-VERSION-TARGET-app.bin`: application-only update at **`0x20000`**.
- `ckl-haier-zigbee-VERSION-TARGET.zip`: complete split-image bundle, debug ELF,
  converter, documentation, build manifest and third-party notices.
- Matching `.bin.sha256` and `.zip.sha256` files.

The release job verifies that all 36 assets are present, checksums match, binary
images match their bundles, partition layouts are expected, and all bundles
identify the same clean source revision. The download table marks H21, H4 and S31
as preview.

If a release already exists for the tag, its title, status and hand-written notes
are retained. Only the section between `<!-- firmware-assets:start -->` and
`<!-- firmware-assets:end -->` is replaced on reruns; matching asset names are
replaced, while unrelated attachments are left alone. Publishing a release through
GitHub also triggers this flow; its tag must match `VERSION`. A manual CI run with
a version tag selected can retry it. Do not move a published tag to another commit.

New releases start as drafts and are published only once all assets upload.
Versions `0.x` and SemVer pre-release versions are marked as pre-releases.
An interrupted upload leaves a marked draft that a rerun can finish; unrelated
existing drafts are not automatically published. A new release keeps GitHub's
generated change notes above the firmware table. Releases created using
`GITHUB_TOKEN` do not recursively trigger another workflow.

## Manual build and validation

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
4. Verify that `dist/` contains a `.zip`, `-factory.bin`, `-app.bin` and matching
   `.sha256` files for **each** target and version. Check each archive's
   `manifest.json`, checksums, notices and target-specific `flash_args`. Keep
   binaries from different targets separate.
5. Follow [the flashing checklist](flashing.md) for bench validation. Record which
   chips, board revisions, AC protocols and coordinators were actually tested.
   Successful builds and mock tests are not hardware qualification.

The factory image combines the bootloader, partition table and application, with
`0xFF` padding across the NVS/PHY regions. Flashing it overwrites those regions.
For updates, the app image and the split-image bundle support preserving saved
data on installations with the same partition layout.

To preview the managed release section from a clean checkout and a directory
containing only that version's assets:

```sh
python3 -m tools.release_notes --assets-dir dist \
    --repository-url https://github.com/OWNER/REPO \
    --tag "v$(cat VERSION)" --output release-notes.md
```
