# Caliper JS Package

The private `@caliper/view` workspace has one ES module entry point. The module exports the names from `sdk/js/index.ts`.
In a browser, the module registers both [live elements](../web/browser-elements.md).
Node can import the module without a DOM. Use a browser to create the elements.

## Build Outputs

Run `npm ci` at the repository root. Then run `npm run build -w sdk/js`.
The [app build](setup-and-build.md#caliper-js-bundles) writes four bundles to `build/js/dist/`.
The same command creates the `dist/` folder of the package under `sdk/js/`.
The package uses ES2022 to match the app bundle.

The archive contains `package.json`, `dist/index.js` and the TypeScript declarations for the entry point and its dependencies.
The `types` condition selects `dist/index.d.ts`. The `import` condition selects `dist/index.js`.
The registry checks the manifest and the workspace entry in `package-lock.json` against `entries.product` in `registry/versions.toml`.

The notebook widgets and the replay shell use separate app bundles.
The [WebAssembly views](../web/webgpu-and-renderers.md#package-bundles-and-builds) also have a separate build.
The archive contains no WebAssembly assets. The element uses the [asset base](../web/browser-elements.md#attributes) at run time.

## Archive Check

After the build, run `node tools/package/check-js.mjs` at the repository root.
The script runs `npm pack` and installs the local archive in an empty temporary project.
Both npm commands run offline. TypeScript checks a consumer file with the installed declarations.
Node runs the same file and resolves the package entry point. The script removes the project and archive when the check ends.

Use `node tools/package/check-js.mjs --browser` to include the browser check.
The test in `tests/install/js-package.mjs` uses the Chromium headless shell from the [browser tests](testing.md#views-suite).
It loads the installed module into a page and checks both element registrations.
The `views` job in `.github/workflows/web.yml` runs this command after the workspace tests.
