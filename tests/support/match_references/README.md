# Library Piece References

The base PNGs preserve the built-in renderer output before its removal. The match tests compare library pieces with these fixed images at their original tolerances. Each PNG stores four channels. A depth reference stores the four bytes of each `Depth32Float` value in those channels.

The image baseline comes from commit `dd90f140`. The original renderer at `55bb4f7a` supplied the adjacent `metadata.json` files. Each metadata key names one PNG relative to this folder. A pick record holds its pixel coordinates, primitive value, and item identity. Point and surface records also hold the original camera matrices. Tests check piece IDs at those saved pixels, then check the item fields.

## Environment Profiles

The profile `profiles/metal-paravirtual-24H232` preserves original renderer images from the Metal adapter `Apple Paravirtual device` on macOS build `24H232`. The helper selects the profile before it reads any pixels. It requires the exact adapter name and build `24H232` or `24H241` (macOS 15.8.3). Other Metal environments use the base references. Metadata and comparison tolerances stay the same.

In run `49046068377`, macOS job `150863657833` used the base images on build `24H241`. All nine pixel difference counts matched the counts between the profile and base images. For all seven failures, the first reported pair of pixel values also matched.

The helper reads the case list in `provenance.json`. Each listed case requires its profile PNG, and a missing file fails the test. The test reports the selected profile and image path. An unlisted case uses its base reference.

This profile contains nine PNGs whose decoded pixels differ from the base images. The [diagnostic run](https://github.com/sternbild-org/caliper/actions/runs/45192181014) captured the original renderer at `55bb4f7a` twice on macOS 15.8.2. All 27 original PNGs were identical between runs. The current mesh and graphics suites passed against those originals, and all captured comparisons had zero different pixels. The profile copies only the first original captures.

The adjacent `provenance.json` records the source commits, environment, checksums, and test results. The original graphics suite had failures in its old piece path. These failures did not affect its built-in captures. A new environment profile requires the same comparison against the original renderer and separate image review. The Linux profile below has a different source.

### Linux Vulkan Profile

The profile `profiles/vulkan-nvidia-gb10-580.159.03` requires the Vulkan adapter name `NVIDIA GB10` and driver version `580.159.03`. The device reports both strings. Another adapter or driver uses the base images.

The original renderer has no Vulkan backend for this GPU. The current renderer supplied 42 color images and one depth image. Two captures gave identical PNG bytes. Each file also matched the earlier survey. A side-by-side review found the same shapes, positions and colors in all 42 pairs at normal size. The depth check uses the original surface mask and float comparison.

The [capture record](profiles/vulkan-nvidia-gb10-580.159.03/provenance.json) gives each checksum and the number of pixels that differ from the base. This profile detects changes to the reviewed Vulkan output. It cannot independently prove that the two renderers agree.

## Fixture Order

Each suite assigns image numbers in fixture order. Run the complete test binary through CTest. A filter that omits earlier fixtures changes those numbers and cannot select the correct references. The opt-in capacity tests check derive counts only and require no extra images.

## Baseline Reproduction

Use a separate checkout of `55bb4f7a` to reproduce the original images. Build the seven match targets, then set `CALIPER_MATCH_REFERENCE_WRITE` to an empty output folder. Run the complete match binaries with their default case order. Compare their PNG bytes with this folder before any replacement.

To reproduce metadata, record the decoded result of each original pick with the pixel coordinates that the fixture supplied. Associate these records with the last reference image of that case. For points and surfaces, also record the camera matrices that the fixture gives to the piece. The point radius row also records its radius scale and projection scales. Do not use a library piece to supply a reference identity or image.

A deliberate fixture or graphics change requires separate review of its images, metadata, and tolerances. The current tests read references and never replace them.
