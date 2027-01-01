import parser from '@typescript-eslint/parser';
import imports from 'eslint-plugin-import';
import { entryPoints } from './entry-points.mjs';

export default [{
  files: ['{sdk/js,web}/**/*.{ts,tsx,mts,cts,js,jsx,mjs,cjs}'],
  languageOptions: { parser },
  plugins: { import: imports, caliper: { rules: { 'entry-points': entryPoints } } },
  // Source imports use .js specifiers for .ts files. The node resolver
  // alone would leave those paths unchecked.
  settings: { 'import/resolver': { typescript: true } },
  rules: {
    'caliper/entry-points': 'error',
    'import/no-restricted-paths': ['error', {
      // Caliper JS also runs in notebooks and standalone pages. None of
      // its sources can require the Caliper Web application or its tests.
      zones: [{ target: './sdk/js', from: './web' }],
    }],
  },
}];
