"""Caliper Py imports and default arguments across the interpretation entry points."""
import ast
import inspect
import tomllib
from pathlib import Path
from textwrap import dedent

import pytest
from packaging.requirements import Requirement

from caliper import _trace_defaults_gen
from caliper.interp import _INTERP_REQUIREMENTS, _features, _graph, _sweep
from caliper.interp._backend import Backend
from caliper.interp._index import LiveFeatureIndex


def test_import_checks_follow_the_interp_extra():
    project = tomllib.loads((Path(__file__).parents[3] / "pyproject.toml").read_text())["project"]
    extra = project["optional-dependencies"]["interp"]
    assert _INTERP_REQUIREMENTS == tuple(Requirement(req).name.replace("-", "_") for req in extra)


@pytest.mark.parametrize("entry, option, owner, name", [
    (_graph.Graph.from_circuit_tracer, "trace_id", _graph, "DEFAULT_TRACE_ID"),
    (Backend.attribute_and_prune, "trace_id", _graph, "DEFAULT_TRACE_ID"),
    (_graph.Tracer.trace, "max_targets", _trace_defaults_gen, "TRACE_MAX_TARGETS"),
    (Backend.attribute_and_prune, "max_feature_nodes", _trace_defaults_gen, "TRACE_MAX_TARGETS"),
    (Backend.top_examples, "allow_online", _features, "DEFAULT_ALLOW_ONLINE"),
    (LiveFeatureIndex, "allow_online", _features, "DEFAULT_ALLOW_ONLINE"),
    (Backend.patch_sweep, "batch_size", _sweep, "PATCH_BATCH_SIZE"),
])
def test_default_uses_the_shared_declaration(entry, option, owner, name):
    assert inspect.signature(entry).parameters[option].default == getattr(owner, name)
    # Equal literals can share an object in Python. Check the reference as well as its value.
    function = entry.__init__ if inspect.isclass(entry) else entry
    args = ast.parse(dedent(inspect.getsource(function))).body[0].args
    defaults = dict(zip((arg.arg for arg in args.kwonlyargs), args.kw_defaults))
    assert ast.unparse(defaults[option]) == name
