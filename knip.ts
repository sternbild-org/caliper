import sdk from './sdk/js/package.json' with { type: 'json' };
import web from './web/package.json' with { type: 'json' };

export default {
  // The registry exports the full set of names and types, but each Caliper JS client uses only a subset.
  "ignoreIssues": { "sdk/js/*.gen.ts": ["exports", "types"] },
  // The shell expands these test patterns into file names for esbuild in both packages.
  "ignoreUnresolved": ["^tests?/\\*\\.node\\.ts$"],
  "workspaces": {
    ".": {
      "entry": ["tests/support/browser/*.ts"],
      "project": ["tests/support/browser/*.ts"]
    },
    "sdk/js": {
      // The package build injects the DOM bindings and selects the WebAssembly adapter.
      "entry": ["entry/*.ts", "node-dom.mjs", "package-wasm.ts", ...Object.values(sdk.appEntryPoints), "tests/*.node.ts"],
      "project": ["**/*.ts", "*.mjs"],
      // The prepack step uses the repository's Python interpreter, outside npm.
      "ignoreBinaries": ["python3"],
      // The registry check compares this file with devices.toml even though no web client imports it.
      "ignoreFiles": ["devices.gen.ts"]
    },
    "web": {
      "entry": [...Object.values(web.browserBuild.pages).map(page => page.entry),
        "test/*.node.ts", "wasm/test/*.mjs", "check-results.mjs"],
      "project": ["src/**/*.ts", "test/**/*.ts", "wasm/test/*.mjs", "*.mjs", "*.ts"]
    }
  }
};
