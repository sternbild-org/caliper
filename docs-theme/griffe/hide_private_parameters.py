"""Griffe extension for the Python API reference: drops private parameters and shows private numeric defaults.

A private parameter has a name that starts with an underscore. A few public calls take one for tests
(``caliper.show(..., _raw=True)``). It stays in the code and out of the rendered signatures. A default can name a
private numeric constant of a module. The reference then shows the number of that constant.
mkdocs.yml loads this file through the ``extensions`` option of mkdocstrings-python.
"""
import ast

import griffe


class HidePrivateParameters(griffe.Extension):
    """Removes ``_name`` parameters from every function and method that Griffe loads.

    It also shows the number of a private module constant that a default names.
    """

    def on_function_instance(self, *, func: griffe.Function, **kwargs) -> None:
        kept = [p for p in func.parameters if not p.name.startswith("_")]
        if len(kept) != len(func.parameters):
            func.parameters = griffe.Parameters(*kept)

    def on_attribute_instance(self, *, node, attr: griffe.Attribute, **kwargs) -> None:
        # Griffe stores literals as text. Use the declaration to distinguish numbers from strings and booleans.
        if not attr.is_private or not isinstance(node, (ast.Assign, ast.AnnAssign)):
            return
        if isinstance(node.parent, ast.Module) and isinstance(node.value, ast.Constant):
            attr.extra[__name__]["numeric"] = type(node.value.value) in (int, float)

    def on_function(self, *, func: griffe.Function, loader: griffe.GriffeLoader, **kwargs) -> None:
        # Imported declarations are available only after Griffe loads the package.
        for parameter in func.parameters:
            default = parameter.default
            if not isinstance(default, (griffe.ExprName, griffe.ExprAttribute)):
                continue
            path = default.reference_path
            if path is None:
                continue
            try:
                declaration = loader.modules_collection.get_member(path)
            except (KeyError, griffe.AliasResolutionError, griffe.CyclicAliasError):
                continue
            if isinstance(declaration, griffe.Attribute) and declaration.extra[__name__].get("numeric"):
                parameter.default = declaration.value
