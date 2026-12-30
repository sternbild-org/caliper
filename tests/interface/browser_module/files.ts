// The test build of the browser module (tools/package/build_wasm.py --tests): the module that ships with the exports of
// module_tests.cpp, under the same file names.

import type { TestInfo } from '@playwright/test';
import fs from 'node:fs';
import path from 'node:path';
import { appSideMissing, REPO } from '../../support/browser/util.js';

const FOLDER = path.join(REPO, 'web', 'wasm', 'build', 'tests');
const FILES = ['caliper-views-loader.js', 'caliper-views.js', 'caliper-views.wasm'];

/**
 * The files of the test build for the server of a page. Without them the test ends: it fails in CI, where a step of the
 * job makes the build, and is skipped with the reason otherwise.
 */
export function testModule(info: TestInfo): (url: string) => string | null {
  if (!FILES.every((f) => fs.existsSync(path.join(FOLDER, f)))) {
    const why = `needs the test build of the WebAssembly views in ${FOLDER} (python tools/package/build_wasm.py --tests)`;
    if (process.env.CI) throw new Error(why);
    appSideMissing(info, why);
  }
  return (url) => (FILES.includes(url.slice(1)) ? path.join(FOLDER, url.slice(1)) : null);
}
