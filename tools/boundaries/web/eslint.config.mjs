import parser from '@typescript-eslint/parser';
import imports from 'eslint-plugin-import';
import { readFileSync } from 'node:fs';
import { entryPoints } from './entry-points.mjs';

const elements = JSON.parse(readFileSync(new URL('../../../sdk/js/elements.json', import.meta.url), 'utf8'));
const elementNames = Object.values(elements.events).map(name => ({
  selector: `Literal[value=${JSON.stringify(name)}]`,
  message: 'Use the shared event in sdk/js/elements.json.',
}));
const selectionRules = [{
  selector: 'CallExpression[callee.property.name=setLineDash] ArrayExpression[elements.length>0]',
  message: 'Use SELECTION_DASH in sdk/js/views/plot.ts.',
}, {
  selector: 'BinaryExpression[left.name=phase] > Literal.right',
  message: 'Use SelectionPhase in sdk/js/views/interact.ts.',
}];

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
}, {
  files: ['sdk/js/{element,controls,docs-embed,widget,controls-widget}.ts'],
  rules: {
    'no-restricted-syntax': ['error', ...elementNames, {
      selector: 'CallExpression[callee.object.name=model][callee.property.name=/^(get|set)$/] > Literal.arguments, Literal[value=/^change:/]',
      message: 'Use the notebook traits in sdk/js/elements.json and observe in sdk/js/widget-model.ts.',
    }, {
      selector: 'TemplateElement[value.raw=/height:\\s*var\\([^)]*,\\s*\\d/], LogicalExpression[left.callee.object.name=model] > Literal.right[raw=/^[0-9]+$/]:not([value=0])',
      message: 'Use viewHeight in sdk/js/elements.json.',
    }, {
      selector: 'AssignmentExpression[left.object.property.name=/^(range|scrubRange)$/][left.property.name=/^(min|max)$/] :matches(BinaryExpression, Literal)',
      message: 'Use FIRST_INDEX and ReplaySource.lastIndex in sdk/js/client/replay.ts.',
    }],
  },
}, {
  files: ['sdk/js/views/{heatmap,points}.ts'],
  rules: { 'no-restricted-syntax': ['error', ...selectionRules] },
}, {
  files: ['sdk/js/views/{series,histogram}.ts'],
  rules: {
    'no-restricted-syntax': ['error', ...selectionRules, {
      selector: 'AssignmentExpression[left.property.name=area] > ObjectExpression.right',
      message: 'Use Plot2D.layoutChart in sdk/js/views/plot.ts.',
    }],
  },
}];
