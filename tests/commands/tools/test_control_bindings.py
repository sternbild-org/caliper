"""Public calls and the control routes use the declarations in _controls_types."""

import ast
import unittest
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.docs.readers import interfaces

ROOT = Path(__file__).resolve().parents[3]
PACKAGE = ROOT / "sdk/python/caliper"


def module(name):
    return ast.parse((PACKAGE / f"{name}.py").read_text(encoding="utf-8"))


def options(module_name, method):
    tree = module(module_name)
    owner, separator, function = method.rpartition(".")
    if separator:
        tree = next(n for n in tree.body if isinstance(n, ast.ClassDef) and n.name == owner)
    args = next(n.args for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == function)
    positional = zip(args.args[-len(args.defaults):], args.defaults)
    return {a.arg: ast.unparse(v) for a, v in [*positional, *zip(args.kwonlyargs, args.kw_defaults)] if v}


class ControlBindings(unittest.TestCase):
    def test_registration_options_agree_with_the_cpp_sdk(self):
        cpp = strip_comments((ROOT / interfaces.CPP).read_text(encoding="utf-8"))
        constants = {n.targets[0].id: n.value.value for n in module("_controls_types").body
                     if isinstance(n, ast.Assign) and isinstance(n.targets[0], ast.Name)
                     and isinstance(n.value, ast.Constant)}
        for name in ("Param", "Action"):
            public = options("_control_calls", name.lower())
            # The decorator form takes its function from Python. C++ requires a callable.
            public.pop("fn", None)
            registered = options("_controls", f"Controls.{name.lower()}")
            values = {key: constants[value] for key, value in registered.items()}
            # Griffe prints the source expression in the public signature.
            self.assertEqual(public, {key: repr(value) for key, value in values.items()})
            defaults = {"unset": None, "empty": None, "false": False, "true": True}
            cpp_fields = interfaces.fields(cpp, name + "Options").rows
            self.assertEqual(values, {key: defaults[value] for key, _, value in cpp_fields})

    def test_intervention_facade_accepts_the_executor_resources(self):
        executor = options("_ablate", "InterventionExecutor.configure")
        self.assertEqual(options("_controls_interventions", "Interventions.configure"), executor)
        self.assertEqual(set(executor.values()), {"NO_RESOURCE"})

    def test_selection_routes_omit_axes_until_a_subscription_supplies_them(self):
        for source, call in (("_controls_types", "Route.on_select"), ("_controls_selection", "_event_items"),
                             ("_controls_selection", "_SelectionMixin._on_select")):
            self.assertEqual(options(source, call)["axes"], "NO_AXES", call)

    def test_broadcast_order_has_one_default(self):
        for source, call in (("_controls", "Controls._publish"), ("_controls_types", "Route._broadcast"),
                             ("_net_controls", "ControlsPort.broadcast_controls"),
                             ("_net_controls", "ControlsPort.broadcast")):
            self.assertEqual(options(source, call)["after_data"], "AFTER_DATA", call)
