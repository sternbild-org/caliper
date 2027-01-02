# Caliper JS Package

The private `@caliper/view` workspace lists its public entry points in the `exports` map of `sdk/js/package.json`.
The root module exports the names from `sdk/js/index.ts`.
In a browser, the module registers both [live elements](../web/browser-elements.md).
Node can import the module without a DOM. Use a browser to create the elements.

## Entry Points

Use `@caliper/view` for the two elements, the stream client and replay.
The other entry points work without a DOM and register no elements.

- Use `@caliper/view/protocol` for the wire codec, message constants, command types and generated wire names, codes and versions.
- Use `@caliper/view/colors` for the palette and colormap functions.
- Use `@caliper/view/client` for `connect`, the `StreamClient` type and the audio query check.
  The `hasAdapter` function checks for a WebGPU adapter before the first mount.
  The `LOADER_FILE` constant gives the file name of the loader in the app bundle.

Each file in `sdk/js/entry/` exports names from the modules that own them. All other package paths are private.

## Build Outputs

Run `npm ci` at the repository root. Then run `npm run build -w sdk/js`.
This command runs `sdk/js/build.mjs`. You can also run `node sdk/js/build.mjs` from the repository root.
The [app build](setup-and-build.md#caliper-js-bundles) writes four bundles to `build/js/dist/`.
The script also empties the `dist/` folder under `sdk/js/`. Then it writes the package modules and their declarations there.
The package and the app use the ES2022 target from `tsconfig.base.json`.
`tools/package/browser.mjs` supplies the ES module options to both builds.
Only the browser bundles use minification because the pages carry the script bytes.

The archive contains `package.json`, the ES modules and the TypeScript declarations for each entry point and its dependencies.
For each entry point, `types` selects its declaration in `dist/entry/` and `import` selects its module in `dist/`.
The registry checks the manifest and the workspace entry in `package-lock.json` against `entries.product` in `registry/versions.toml`.

The notebook widgets and the replay shell use separate app bundles.
The app build can run without WebAssembly. The archive requires all three files from the
[WebAssembly build](../web/webgpu-and-renderers.md#package-bundles-and-builds).
Before you pack the archive, run `python3 tools/package/build_wasm.py` at the repository root.
The npm `prepack` step checks the files in `sdk/python/caliper/_web/`.
It copies the loader, the JavaScript glue and the WebAssembly binary to `dist/wasm/` in the package.

The package uses the [asset base](../web/browser-elements.md#attributes) from `wasm-base`, the stream origin or the recording folder, in that order.
If none supplies a base, the element uses `./wasm/` relative to the package module.
For example, a `ReplaySource` can take bytes with an empty source URL.
A bundler must keep the three files together in `wasm/` beside the output module or supply an explicit `wasm-base`.
If the selected loader fails, the element keeps its [renderer fallback](../web/webgpu-and-renderers.md#renderer-selection).

## Archive Check

After the build, run `node tools/package/check-js.mjs` at the repository root.
The script runs `npm pack` and installs the local archive in an empty temporary project.
Both npm commands run offline. TypeScript checks a consumer file with the installed declarations.
Node runs the same file and resolves each package entry point. The script removes the project and archive when the check ends.

Use `node tools/package/check-js.mjs --browser` to include the browser check.
The test in `tests/install/js-package.mjs` uses the Chromium headless shell from the [browser tests](testing.md#suite-reference).
It loads the installed module into a page and checks both element registrations.
Then `tests/install/js-scene.spec.ts` serves only the temporary project.
The checker resolves symbolic links in the project path before it makes the module URL relative to the server root.
Chromium uses SwiftShader to draw a scene from the installed package without `wasm-base`.
The test supplies a mesh through the replay frame interface and checks the WebAssembly counters after the draw.
The test reports failed requests, page errors, console errors and the scene notice from startup through the draw.
The `views` job in `.github/workflows/web.yml` runs this command after the workspace tests.
