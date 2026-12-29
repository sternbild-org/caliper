# Caliper JS Package

The private `@caliper/view` workspace has one ES module entry point. The module exports the names from `sdk/js/index.ts`.
In a browser, the module registers both [live elements](../web/browser-elements.md).
Node can import the module without a DOM. Use a browser to create the elements.

## Build Outputs

Run `npm ci` at the repository root. Then run `npm run build -w sdk/js`.
This command runs `sdk/js/build.mjs`. You can also run `node sdk/js/build.mjs` from the repository root.
The [app build](setup-and-build.md#caliper-js-bundles) writes four bundles to `build/js/dist/`.
The script also writes the package module and its declarations to the `dist/` folder under `sdk/js/`.
The package uses ES2022 to match the app bundle.

The archive contains `package.json`, `dist/index.js` and the TypeScript declarations for the entry point and its dependencies.
The `types` condition selects `dist/index.d.ts`. The `import` condition selects `dist/index.js`.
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
Node runs the same file and resolves the package entry point. The script removes the project and archive when the check ends.

Use `node tools/package/check-js.mjs --browser` to include the browser check.
The test in `tests/install/js-package.mjs` uses the Chromium headless shell from the [browser tests](testing.md#views-suite).
It loads the installed module into a page and checks both element registrations.
Then `tests/install/js-scene.spec.ts` serves only the temporary project.
The checker resolves symbolic links in the project path before it makes the module URL relative to the server root.
Chromium uses SwiftShader to draw a scene from the installed package without `wasm-base`.
The test supplies a mesh through the replay frame interface and checks the WebAssembly counters after the draw.
The test reports failed requests, page errors, console errors and the scene notice from startup through the draw.
The `views` job in `.github/workflows/web.yml` runs this command after the workspace tests.
