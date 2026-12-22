import parser from '@typescript-eslint/parser';
import imports from 'eslint-plugin-import';

export default [{
  files: ['sdk/js/**/*.ts', 'web/src/**/*.ts'],
  languageOptions: { parser },
  plugins: { import: imports },
  // Source imports use .js specifiers for .ts files. The node resolver
  // alone would leave those paths unchecked.
  settings: { 'import/resolver': { typescript: true } },
  rules: {
    'import/no-restricted-paths': ['error', {
      // Caliper JS also runs in notebooks and standalone pages. None of
      // its sources can require the Caliper Web application or its tests.
      zones: [{ target: './sdk/js', from: './web' }],
    }],
  },
}];
