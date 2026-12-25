# Library Draw Fixtures

Each CBOR file contains the draw inputs for one library piece. The test loads the current piece from the embedded library. It gives the piece the resources, camera and parameters of the corresponding match test. It checks the result against the original PNG in `tests/support/match_references`.

## Source

The fixtures come from the seven `tests/interface/*_match` suites at `b63941e123`. Each suite ran twice on Linux with the producer and the offscreen graphics backend. At each call to `DrawRuntime::set_resource`, the capture took the resource description and its bytes. At `DrawRuntime::encode`, it took the frame inputs. Both captures gave the same bytes. Each row uses the original image number, including gaps in the set of rows.

The files contain no output pixels or pick results. They test the draw side from the point where the producer publishes a resource. A change to a resource layout needs the corresponding change to the inputs. Keep the match tests as the source of the data and the saved images as the independent reference.

## File Layout

The top level is an array. Each entry has the fixture name in `name`, the original PNG name in `file` and the ordered program inputs in `draws`. The programs share one target. For depth offsets, the second program draws over the first.

Each program has a pick ID, a clip matrix, a pixel ratio, the packed parameters and an array of resources. An absent view matrix or eye has all zeros. Each resource has an ID, a count and a byte string. Textures also have dimensions and a format. Narrow buffers have an element count. The parameters and resources use the little-endian layout of the piece.

For the four largest inputs, `generate` replaces the byte string. The generators in `picture_capacity.h` use the point cloud, knot and terrain formulas of the match tests. This keeps the large arrays out of the repository.
