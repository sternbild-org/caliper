"""Griffe extension for the Python API reference: drops parameters whose names start with an underscore.

A few public calls take a private keyword for tests (``caliper.show(..., _raw=True)``). They stay in the code and
out of the rendered signatures. mkdocs.yml loads this file through the ``extensions`` option of mkdocstrings-python.
"""
import ast

import griffe


class HidePrivateParameters(griffe.Extension):
    """Removes ``_name`` parameters from every function and method that Griffe loads."""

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
