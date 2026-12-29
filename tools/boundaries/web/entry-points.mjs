// Check the written package name as well as the file that an import reaches.
// The boundaries job installs only its own tools, so workspace links and
// built entry points need not exist when ESLint reads the source.
import { readFileSync } from 'node:fs';
import path from 'node:path';
import { createTypeScriptImportResolver } from 'eslint-import-resolver-typescript';

const sdk = JSON.parse(readFileSync('sdk/js/package.json', 'utf8'));
const web = JSON.parse(readFileSync('web/package.json', 'utf8'));
const entries = new Set(Object.keys(sdk.exports).map(key => sdk.name + key.slice(1)));
const webResolver = createTypeScriptImportResolver({ project: 'web/tsconfig.json' });
const sdkResolver = createTypeScriptImportResolver({ project: 'sdk/js/tsconfig.json' });

function inside(file, folder) {
  const relative = path.relative(folder, file);
  return relative !== '..' && !relative.startsWith('..' + path.sep) && !path.isAbsolute(relative);
}

function namesPackage(id, name) {
  return id === name || id.startsWith(name + '/');
}

export const entryPoints = {
  create(context) {
    const file = context.filename;
    const fromWeb = inside(file, 'web');
    const resolver = fromWeb ? webResolver : sdkResolver;
    const tests = inside(file, 'web/test') || inside(file, 'web/src/mock');

    function check(node) {
      const id = node?.type === 'TemplateLiteral' && !node.expressions.length
        ? node.quasis[0].value.cooked : node?.value;
      if (typeof id !== 'string') return;
      if (fromWeb && entries.has(id)) {
        if (id === sdk.name + '/testing' && !tests) {
          context.report({ node, message: `${id} is only for web/test and web/src/mock.` });
        }
        return;
      }
      const other = fromWeb ? sdk : web;
      const folder = fromWeb ? 'sdk/js' : 'web';
      // Include relative paths to build outputs even before the build runs.
      const direct = (id.startsWith('.') || path.isAbsolute(id)) && path.resolve(path.dirname(file), id);
      const target = resolver.resolve(id, file).path;
      if (namesPackage(id, other.name) || (direct && inside(direct, folder)) || (target && inside(target, folder))) {
        context.report({ node, message: fromWeb
          ? `Use a declared entry point of ${sdk.name} instead of ${id}.`
          : `${sdk.name} cannot import ${id} from Caliper Web.` });
      }
    }

    return {
      'ImportDeclaration, ExportNamedDeclaration, ExportAllDeclaration, ImportExpression, TSImportType':
        node => check(node.source),
      TSExternalModuleReference: node => check(node.expression),
      'CallExpression[callee.name="require"]': node => check(node.arguments[0]),
    };
  },
};
