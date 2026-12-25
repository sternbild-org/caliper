# Library Draw Fixtures

Each CBOR file contains the draw inputs for one library piece. The test loads the current piece from the embedded library. It gives the piece the resources, camera and parameters of the corresponding match test. It compares the result with the PNG that the [reference profile](../../match_references/README.md#environment-profiles) selects.

## Source

The fixtures come from the seven `tests/interface/*_match` suites at `b63941e123`. Each suite ran twice on Linux with the producer and the offscreen graphics backend. At each call to `DrawRuntime::set_resource`, the capture took the resource description and its bytes. At `DrawRuntime::encode`, it took the frame inputs. Both captures gave the same bytes. Each row uses the original image number. The 92 color fixtures also supply one depth check for the surface.

The files contain no output pixels or pick results. They test the draw side from the point where the producer publishes a resource. A change to a resource layout needs the corresponding change to the inputs. Use the match suites as the source of the inputs. The base PNGs come from the original renderer.

## File Layout

The top level is an array. Each entry has the fixture name in `name`, the original PNG name in `file` and the ordered program inputs in `draws`. The programs share one target. For depth offsets, the second program draws over the first. A mesh with `flat` set to true uses the flat-face rule. The `depth` field names the depth PNG for the same draw.

Each program has a pick ID, a clip matrix, a pixel ratio, the packed parameters and an array of resources. An absent view matrix or eye has all zeros. Each resource has an ID, a count and a byte string. Textures also have dimensions and a format. Narrow buffers have an element count. The parameters and resources use the little-endian layout of the piece.

For the seven largest inputs, `generate` replaces the byte string. The generators in `picture_capacity.h` use the match fixtures for the arrows, boxes, mesh, point cloud, knots and terrain. This keeps the large arrays out of the repository.
