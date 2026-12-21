"""Move Caliper JS tests and the browser fixtures that both projects use."""

from pathlib import Path
import subprocess

TESTS = (
    "audio-codec.node", "blueprint-colormaps.node", "controls-text.node",
    "interpretation.node", "interventions.node", "replay.node", "socket.node",
    "text-params.node", "controls-text.fixture", "codec.spec", "codec32.spec",
    "colormap.spec", "controls-text.spec", "controls.spec", "edges.spec",
    "fallback.spec", "linked.spec", "perf.spec", "points3d.spec", "renderer.spec",
    "replay.spec", "views.spec", "pages", "producer",
)
SHARED = ("util", "colormap_cases")


def move(name, folder):
    source = Path("web/test", name + ".ts")
    target = Path(folder, source.name)
    target.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "mv", source, target], check=True)
    return target


def main():
    for name in SHARED:
        move(name, "tests/support/browser")
    for name in TESTS:
        path = move(name, "sdk/js/tests")
        text = path.read_text().replace("../../sdk/js/", "../")
        text = text.replace("../../tests/support/fixtures/", "../../../tests/support/fixtures/")
        text = text.replace("path.resolve(here, '..', '..'", "path.resolve(here, '..', '..', '..'")
        path.write_text(text)

    for folder, prefix in [("web/test", "../../"), ("sdk/js/tests", "../../../")]:
        for path in Path(folder).glob("*.ts"):
            text = path.read_text()
            for name in SHARED:
                text = text.replace(f"'./{name}.js'", f"'{prefix}tests/support/browser/{name}.js'")
            if text != path.read_text():
                path.write_text(text)

    for name in (
        "registry/env.toml", "docs/development/testing.md", "docs/development/control-kind-addition.md",
        "sdk/js/docs-embed.ts", "tests/support/shaders/colormap_cases_tool.cpp",
        "web/test/fixtures/make_lut_index.py", "web/test/mock_server.py", "web/wasm/src/points_parity.h",
    ):
        path = Path(name)
        text = path.read_text()
        for test in TESTS:
            text = text.replace(f"web/test/{test}.ts", f"sdk/js/tests/{test}.ts")
        path.write_text(text)


if __name__ == "__main__":
    main()
