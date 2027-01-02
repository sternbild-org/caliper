// Both npm workspaces consume the app bundles. Only Caliper JS builds package modules.
import { fileURLToPath } from 'node:url';
import sdk from '../../sdk/js/package.json' with { type: 'json' };
import config from '../../tsconfig.base.json' with { type: 'json' };

export { sdk };
export const appOutDir = fileURLToPath(new URL('../../sdk/js/' + sdk.appOutDir, import.meta.url));

// The pages load ES modules. Use the same syntax level as the type checker.
export const moduleOptions = { bundle: true, format: 'esm', target: config.compilerOptions.target };

// Pages and app files ship inline or over the network. Keep the package modules readable.
export function browserOptions(options) {
  const common = { ...moduleOptions, minify: true, legalComments: 'none', logLevel: 'warning' };
  for (const key of Object.keys(options)) {
    if (key in common) throw new Error(`Duplicate ${key} in browser build. See tools/package/browser.mjs and tsconfig.base.json.`);
  }
  return { ...common, ...options };
}
