"""Report unused functions, methods, classes and unreachable code in Python.

Run Vulture once over all tracked files because modules, tests and tools use
one another. Ruff checks imports and local variables. Vulture compares names
only: a function that shares its name with a used one passes, and a function
that only a test calls passes.
"""
import os
import subprocess

from vulture import Vulture

# These decorators register the function with its caller.
DECORATORS = ["@pytest.fixture", "@atexit.register", "@traitlets.validate"]

# A library or a file outside Python calls each of these names.
NAMES = [
    # Python calls the module attribute hook of PEP 562.
    "__getattr__",
    # http.server and html.parser call the methods of their handlers.
    "do_GET", "do_POST", "log_message",
    "handle_starttag", "handle_endtag", "handle_data",
    # pytest calls the hooks of a conftest file.
    "pytest_*",
    # MkDocs calls the hooks, and Griffe loads the extension by its class.
    "on_pre_build", "on_files", "on_page_markdown", "on_post_page",
    "HidePrivateParameters", "on_function_instance",
    # Pydantic AI calls the methods of a model, a toolset and a capability.
    "request_stream", "get_tools", "call_tool",
    "get_serialization_name", "prepare_model_request", "on_model_request_error",
    # Client programs call this documented method of a hub connection.
    "wait_connected",
    # The module looks up its packer or command by a computed name.
    "pack_*", "cmd_*",
    # A child process imports this function by name.
    "_run_cuda_mnist",
    # selftest.ipynb uses the mock stream, and Vulture does not read notebooks.
    "MockCanvas", "MockStreamServer", "write_report",
]


def main() -> int:
    paths = subprocess.check_output(["git", "ls-files", "-z", "--", "*.py"])
    scan = Vulture(ignore_names=NAMES, ignore_decorators=DECORATORS)
    scan.scavenge(os.fsdecode(paths).split("\0")[:-1])
    # Attributes and variables stay out. A library reads many of them, and an
    # argument can exist only because a callback receives it.
    findings = (scan.unused_funcs + scan.unused_methods + scan.unused_classes
                + scan.unused_props + scan.unreachable_code)
    for item in findings:
        print(item.get_report())
    return scan.exit_code or int(bool(findings))


if __name__ == "__main__":
    raise SystemExit(main())
