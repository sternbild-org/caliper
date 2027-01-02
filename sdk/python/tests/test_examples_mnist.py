"""Check the MNIST example, its training output and its live probes."""

import ast
import hashlib
import subprocess
import sys
from json import loads
from pathlib import Path
from string import Formatter
from types import SimpleNamespace

import pytest
from _platform import has_cuda_slots


_DEMO = Path(__file__).resolve().parents[3] / "examples/mnist"


_BLOCK_TRANSFORMER_LENS = """
import sys

class _BlockTransformerLens:
    def __init__(self, inner):
        self._inner = inner

    def find_spec(self, fullname, path=None, target=None):
        if fullname == "transformer_lens" or fullname.startswith("transformer_lens."):
            return None
        fn = getattr(self._inner, "find_spec", None)
        return None if fn is None else fn(fullname, path, target)

sys.meta_path = [_BlockTransformerLens(f) for f in sys.meta_path]
"""


_REPORTS = ("_STEP_LOSS", "_LEARNING_RATE", "_EPOCH_SUMMARY", "_FINAL_SUMMARY")


def _mnist_batch(monkeypatch):
    import torch

    from caliper.examples import mnist

    inputs = torch.linspace(-0.4, 1.2, 2 * 28 * 28).reshape(2, 1, 28, 28)
    labels = torch.tensor([3, 7])
    batch = [(inputs, labels)]
    monkeypatch.setattr(mnist, "load_mnist", lambda *_: (batch, batch, None))
    projection = torch.linspace(-1.0, 1.0, 128 * 3).reshape(128, 3)
    monkeypatch.setattr(mnist, "make_probe", lambda *_: (inputs, labels, projection))
    return inputs, labels, projection


def test_examples_mnist_help_without_interp_extra():
    code = _BLOCK_TRANSFORMER_LENS + """
import runpy

sys.argv = ["caliper.examples.mnist", "--help"]
try:
    runpy.run_module("caliper.examples.mnist", run_name="__main__")
except SystemExit as exc:
    assert exc.code == 0, exc.code
else:
    raise AssertionError("expected SystemExit(0) from --help")
assert "caliper.interp" not in sys.modules
"""
    out = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, check=True)
    assert "usage:" in out.stdout.lower()


def test_robustness_is_repeatable_for_a_seed_and_a_step_and_names_its_draws():
    import torch
    from caliper.examples import mnist

    torch.manual_seed(0)
    model = mnist.Net()
    x = torch.randn(8, 1, 28, 28)
    y = torch.randint(0, 10, (8,))
    first = mnist.robustness(model, x, y, seed=1, step=5)
    model.eval()
    with torch.no_grad():
        logits = model(x)
    again = mnist.robustness(model, x, y, seed=1, step=5, logits=logits)
    assert first[:3] == again[:3]
    other = mnist.robustness(model, x, y, seed=1, step=6)
    natural, random_accuracy, worst_accuracy, draws = first
    assert draws.shape == (8, 5 * mnist.ROBUST_DRAWS)
    assert torch.equal(draws, again[3]) and not torch.equal(draws, other[3])
    stamped = mnist.stamp_robust_draws(draws, 5)
    assert stamped.shape == (8, 5 * mnist.ROBUST_DRAWS + 1)
    assert torch.equal(stamped[:, :-1], draws)
    assert torch.all(stamped[:, -1] == 5)
    # The draws stay inside the attack space of the paper.
    assert draws[:, 0::5].abs().max() <= mnist.ROBUST_SHIFT_MAX
    assert draws[:, 2::5].abs().max() <= mnist.ROBUST_ANGLE_MAX
    assert 0.0 <= natural <= 1.0 and 0.0 <= random_accuracy <= 1.0 and 0.0 <= worst_accuracy <= 1.0


def test_worst_of_ten_accuracy_equals_the_share_of_digits_whose_ten_draws_are_all_right():
    import torch
    from caliper.examples import mnist

    torch.manual_seed(2)
    model = mnist.Net()
    x = torch.randn(16, 1, 28, 28)
    y = torch.randint(0, 10, (16,))
    natural, random_accuracy, worst_accuracy, draws = mnist.robustness(model, x, y, seed=3, step=1)
    wrong = draws[:, 4::5]
    # The reference keeps a wrong transform whenever one exists, thus a digit is right only when all ten are right.
    assert worst_accuracy == pytest.approx((wrong.sum(dim=1) == 0).float().mean().item())
    assert random_accuracy == pytest.approx((1.0 - wrong[:, 0]).mean().item())


def test_the_kept_transform_follows_the_update_rule_of_the_reference_attack():
    import torch
    from caliper.examples import mnist

    loss = torch.tensor([
        [1.0, 3.0, 2.0],  # all right: the highest loss is kept
        [2.0, 1.5, 1.8],  # the first wrong transform is kept, and a later wrong one with a lower loss than the
                          # right one before it does not replace it (spatial_attack.py, perturb_grid)
        [0.5, 0.7, 2.5],  # wrong, then a wrong one with a loss above every loss so far replaces it
    ])
    correct = torch.tensor([
        [True, True, True],
        [True, False, False],
        [False, True, False],
    ])
    assert mnist.kept_transform(loss, correct).tolist() == [1, 1, 2]


def test_mnist_offers_the_untrained_probe_before_the_first_update(monkeypatch):
    import torch

    import caliper
    from caliper.examples import mnist

    inputs, labels, projection = _mnist_batch(monkeypatch)

    offered = {}
    snapshots = {}
    model = None
    expected_logits = None

    def watch(watched, *_args, **_kwargs):
        nonlocal model, expected_logits
        model = watched
        with torch.no_grad():
            expected_logits = watched.eval()(inputs)
        watched.train()
        return SimpleNamespace(_run=None, remove=lambda: None)

    def offer(name, source, *_args, **_kwargs):
        offered[name] = source

    def read(name):
        return (offered[name]() if callable(offered[name]) else offered[name]).detach().clone()

    def update(name=None):
        names = offered if name is None else [name]
        for key in names:
            snapshots.setdefault(key, []).append(read(key))

    monkeypatch.setattr(caliper, "watch", watch)
    monkeypatch.setattr(caliper, "offer", offer)
    monkeypatch.setattr(caliper, "update", update)
    for name in ("show", "points", "series", "histogram", "finish", "close"):
        monkeypatch.setattr(caliper, name, lambda *_args, **_kwargs: None)

    assert mnist.main(["--mode", "none", "--steps", "1", "--device", "cpu"]) == 0
    trained = {}
    model.conv1.register_forward_hook(lambda _mod, _inp, out: trained.update(act=out[0].relu()))
    model.fc1.register_forward_hook(lambda _mod, _inp, out: trained.update(embedding=out.relu() @ projection))
    with torch.no_grad():
        model.eval()(inputs)
    for name, value in (("conv1.filters", model.conv1.weight.squeeze(1)), ("fc1.weight.hist", model.fc1.weight),
                        ("conv1.act", trained["act"]), ("embedding", trained["embedding"])):
        torch.testing.assert_close(snapshots.pop(name), [value.detach()])
        # The finished run reads the source again after the training.
        torch.testing.assert_close(read(name), value.detach())
    assert set(snapshots) == {"probe.class_separation.labels", "probe.class_separation.images", "probe.class_separation.logits"}
    assert len(snapshots["probe.class_separation.labels"]) == len(snapshots["probe.class_separation.images"]) == 1
    assert len(snapshots["probe.class_separation.logits"]) == 2
    torch.testing.assert_close(snapshots["probe.class_separation.labels"][0], labels.int().unsqueeze(0))
    pixels = (inputs.flatten(1) * mnist.MNIST_STD[0] + mnist.MNIST_MEAN[0]).clamp(0, 1)
    torch.testing.assert_close(snapshots["probe.class_separation.images"][0], pixels)
    torch.testing.assert_close(snapshots["probe.class_separation.logits"][0], expected_logits)
    with torch.no_grad():
        torch.testing.assert_close(snapshots["probe.class_separation.logits"][1], model.eval()(inputs))
    assert not torch.equal(snapshots["probe.class_separation.logits"][0], snapshots["probe.class_separation.logits"][1])


def _printf_format(template):
    # The native trainer passes step counts as long long and epochs as int.
    integers = {"step": "lld", "epoch": "d", "epochs": "d"}
    parts = []
    for label, field, spec, _ in Formatter().parse(template):
        parts.append(label.replace("%", "%%"))
        if field:
            parts.append("%" + (spec or integers[field]))
    return "".join(parts) + r"\n"


def test_trainer_and_notebook_use_the_mnist_output_formats():
    from caliper.examples import mnist

    # The managed probe tests also import this module outside the source tree.
    from tools.boundaries.check_test_design import native_strings
    from tools.boundaries.native_source import strip_comments

    def source(name):
        return strip_comments((_DEMO / name).read_text(encoding="utf-8"))

    trainer = source("train.cpp")
    formats = set(native_strings(trainer))
    for name in _REPORTS:
        expected = _printf_format(getattr(mnist, name))
        assert expected in formats, f"train.cpp must match mnist.{name}: {expected}"

    cells = loads((_DEMO / "train.ipynb").read_text(encoding="utf-8"))["cells"]
    training = next(cell for cell in cells if cell["id"] == "train")
    notebook = ast.unparse(ast.parse("".join(training["source"])))
    for name in ("_EPOCH_SUMMARY", "_FINAL_SUMMARY"):
        columns = getattr(mnist, name).split("  ")
        # The native trainer can omit evaluation. The notebook omits only the step rate.
        short = "  ".join(c for c in columns if "{test_" not in c)
        assert _printf_format(short) in formats, f"train.cpp without evaluation must match mnist.{name}"
        summary = "  ".join(c for c in columns if "{rate:" not in c)
        summary = summary.replace("{epochs}", "{EPOCHS}").replace("{test_acc:", "{100.0 * test_acc:")
        expected = ast.unparse(ast.parse(f"print(f{summary!r})"))
        assert expected in notebook, f"train.ipynb must match mnist.{name}: {expected}"

    prefix, suffix = mnist._APP_ATTACH_TIMEOUT.split("{seconds:.0f}")
    timeout = (f'std::cerr << "{prefix}" << std::fixed << std::setprecision(0) '
               f'<< args.wait << "{suffix}\\n";')
    assert timeout in " ".join(line.strip() for line in trainer.splitlines()), "mnist._APP_ATTACH_TIMEOUT"
    assert f'title = "{mnist._WINDOW_TITLE}"' in source("window_mac.h"), "mnist._WINDOW_TITLE"
    assert f'is_hidden, "{mnist._WINDOW_TITLE}")' in source("platform/presentation_mac.hpp"), "mnist._WINDOW_TITLE"


def test_mnist_window_reports_the_training_results(monkeypatch, capsys):
    import caliper
    from caliper.examples import mnist

    _mnist_batch(monkeypatch)
    titles = []
    monkeypatch.setattr(caliper, "window", lambda *_, title: titles.append(title))
    # Mark the declarations to distinguish their output from a second literal.
    for name in ("_WINDOW_TITLE", *_REPORTS):
        monkeypatch.setattr(mnist, name, name + " " + getattr(mnist, name))
    assert mnist.main(["--mode", "window", "--linger", "0", "--device", "cpu",
                       "--epochs", "1", "--log-every", "1", "--print-lr"]) == 0
    assert titles == [mnist._WINDOW_TITLE]
    lines = capsys.readouterr().out.splitlines()
    assert tuple(line.split()[0] for line in lines if line.startswith("_")) == _REPORTS


def test_mnist_app_reports_the_requested_wait(monkeypatch, capsys):
    from caliper.examples import mnist

    _mnist_batch(monkeypatch)
    # A fractional input exercises the whole-second format without a real wait.
    seconds = 2.75
    monkeypatch.setattr(mnist, "wait_for_app", lambda _: False)
    monkeypatch.setattr(mnist, "_APP_ATTACH_TIMEOUT", "app " + mnist._APP_ATTACH_TIMEOUT)
    assert mnist.main(["--mode", "app", "--device", "cpu", "--wait", str(seconds)]) == 3
    assert mnist._APP_ATTACH_TIMEOUT.format(seconds=seconds) in capsys.readouterr().err.splitlines()


@pytest.mark.parametrize("private", [(), ("CALIPER_RUN_LINK_FILE",), ("CALIPER_RUN_DIR", "CALIPER_RUN_LINK_FILE")])
def test_app_mode_names_the_link_only_without_a_link_file(tmp_path, monkeypatch, capsys, private):
    """The output of a managed run is a log for other readers. Its link file holds the link."""
    import torch

    from caliper import _managed
    from caliper.examples import mnist

    inputs = torch.linspace(-0.4, 1.2, 2 * 28 * 28).reshape(2, 1, 28, 28)
    labels = torch.tensor([3, 7])
    batch = [(inputs, labels)]
    monkeypatch.setattr(mnist, "load_mnist", lambda *_: (batch, batch, None))
    monkeypatch.setattr(mnist, "make_probe", lambda *_: (inputs, labels, torch.zeros(128, 3)))
    for name in _managed._VARS:
        monkeypatch.delenv(name, raising=False)
    link = tmp_path / "link"
    for name in private:
        monkeypatch.setenv(name, str(link if name == _managed.ENV_LINK else tmp_path))

    # No app attaches and the wait is zero, so the example prints how to attach and ends with 3.
    assert mnist.main(["--mode", "app", "--wait", "0", "--device", "cpu"]) == 3
    out, err = capsys.readouterr()
    assert "press F4 (Attach Session) and open this script's row" in out
    assert ("token=" in out) is not bool(private)
    assert "token=" not in err
    assert link.exists() is bool(private)


def _run_cuda_mnist(case):
    """Run in the model process, where we can check the publications before interpreter exit."""
    import os

    import torch
    from cuda.bindings import driver
    from torch.optim.optimizer import register_optimizer_step_pre_hook

    import caliper
    from caliper import _publish
    from caliper.examples import mnist

    names = set(_PROBE_INPUTS)
    published = set()
    publish = _publish._publish_many

    def observe(values, **kwargs):
        publish(values, **kwargs)
        for name in names.intersection(values):
            # The programs read the memory of the default allocator.
            assert driver.cuPointerGetAttribute(
                driver.CUpointer_attribute.CU_POINTER_ATTRIBUTE_MEMORY_TYPE, _publish._resolve(name).data_ptr()
            ) == (driver.CUresult.CUDA_SUCCESS, driver.CUmemorytype.CU_MEMORYTYPE_DEVICE)
            published.add(name)
        if names <= values.keys():
            assert torch.isnan(values["robust.draws"]).all()
            if case == "pace":
                publish({"probe.logits": replacement})

    _publish._publish_many = observe
    # Step 1 refreshes the probe. Step 3 forces the last refresh before the default interval.
    args = ["--mode", "app", "--device", "cuda", "--steps", "3", "--seed", "1", "--wait", "inf"]
    if case == "pace":
        unrelated, replacement = torch.zeros(1), torch.ones(1)
        _publish.publish("unrelated", unrelated)
        with pytest.raises(ValueError, match="pace must be a finite number of seconds >= 0"):
            mnist.main(args + ["--pace", "-1"])
        torch.testing.assert_close(_publish._resolve("unrelated"), unrelated)
        torch.testing.assert_close(_publish._resolve("probe.logits"), replacement)
        names.remove("probe.logits")
    elif case == "link":
        # The managed watch writes its link after the server opens and the actions attach.
        link = Path(os.environ["CALIPER_RUN_LINK_FILE"])
        link.mkdir()
        with pytest.raises(IsADirectoryError) as error:
            mnist.main(args)
        assert error.value.filename2 == str(link)
    elif case == "no-viewer":
        assert mnist.main(args + ["--wait", "0"]) == 3
    else:
        def first_checkpoint(*_):
            hook.remove()
            caliper.pause()

        with register_optimizer_step_pre_hook(first_checkpoint) as hook, pytest.raises(SystemExit) as done:
            mnist.main(args)
        assert done.value.code == 0

    assert caliper._ROUTES.server() is None
    assert not caliper._CTL.actions
    assert all(_publish._resolve(name) is None for name in names)
    assert published == set(_PROBE_INPUTS)


@pytest.fixture
def managed_cuda_mnist(tmp_path, request):
    import torch

    if not has_cuda_slots or not torch.cuda.is_available():
        pytest.skip("requires Linux CUDA")

    from caliper.examples import mnist
    from test_managed_run import Run
    from test_mnist_idx_loader import _has_real_mnist

    assert _has_real_mnist(mnist.DEFAULT_DATA_DIR), "Set CALIPER_MNIST_DATA_DIR to the local MNIST IDX cache"
    # Run sets PYTHONPATH to the producer package. The test runner can supply pytest separately.
    script = f"""
import sys
sys.path.insert(0, {str(Path(__file__).parent)!r})
sys.path.append({str(Path(pytest.__file__).parent.parent)!r})
from test_examples_mnist import _run_cuda_mnist
_run_cuda_mnist({request.param!r})
"""
    child = Run(tmp_path, script, request.param, "native")
    try:
        yield child
    finally:
        child.close()


@pytest.mark.gpu(device="cuda")
@pytest.mark.parametrize("managed_cuda_mnist", ["pace", "link", "no-viewer"], indirect=True)
def test_managed_cuda_mnist_releases_probes_on_startup_exit(managed_cuda_mnist):
    child = managed_cuda_mnist
    assert child.proc.wait() == 0, child.output()


# One pixel, label, draw step, horizontal shift and ten class scores for the first digit.
_PROBE_INPUTS = ("probe.images", "probe.labels", "probe.logits", "robust.draws")
_READ_PROBE = """
@group(0) @binding(0) var<storage, read> images: array<f32>;
@group(0) @binding(1) var<storage, read> labels: array<i32>;
@group(0) @binding(2) var<storage, read> logits: array<f32>;
@group(0) @binding(3) var<storage, read> draws: array<f32>;
@group(0) @binding(4) var<storage, read_write> out: array<f32>;
@compute @workgroup_size(1)
fn read_probe() {
    out[0] = images[8u * 28u + 14u];
    out[1] = f32(labels[0]);
    out[2] = draws[50];  // Ten draws of five fields, then the step.
    out[3] = draws[0];
    for (var i = 0u; i < 10u; i++) { out[4u + i] = logits[i]; }
}
"""


@pytest.mark.gpu(device="cuda")
@pytest.mark.parametrize("managed_cuda_mnist", ["train"], indirect=True)
def test_managed_cuda_mnist_refreshes_importable_probes(managed_cuda_mnist):
    import torch
    from caliper import _wire as w
    from caliper.examples import mnist
    from net_helpers import views_entry
    from test_managed_run import _close, _stream
    from test_net_controls import Viewer, run

    child = managed_cuda_mnist
    raw = mnist.DEFAULT_DATA_DIR / "MNIST" / "raw"
    pixel = mnist._read_idx_images(raw / "t10k-images-idx3-ubyte")[0, 8, 14].item() / 255
    label = mnist._read_idx_labels(raw / "t10k-labels-idx1-ubyte")[0].item()
    caps = [w.CAP_CONTROLS, w.CAP_PROGRAMS, w.CAP_TIMELINES, w.CAP_FINISHED_RUNS]
    decl = {"inputs": [{"var": name.split(".")[1], "source": "live:" + name} for name in _PROBE_INPUTS],
            "output": {"kind": "tensor", "shape": [1, 14]}, "workgroups": [1, 1, 1]}

    async def exercise():
        async with Viewer(_stream(child.link()), caps) as viewer:
            async def subscribe(sub, name):
                await views_entry(viewer, name)
                await viewer.send(w.Subscribe(sub, name, sub))
                reply = await viewer.expect(w.ViewReply, lambda msg: msg.sub == sub)
                assert not reply.error, reply

            async def install(sub, pid):
                sha = hashlib.sha256(_READ_PROBE.encode()).hexdigest()
                await viewer.send(w.Program(sub, w.PROGRAM_SET, pid, decl, _READ_PROBE, sha))
                state = await viewer.expect(w.ProgramState, lambda msg: msg.request_id == sub)
                program = next(p for p in state.programs if p["id"] == pid)
                assert not program.get("error"), program
                await subscribe(sub, "program." + pid)

            async def read(sub, step):
                frame = await viewer.expect(w.Snapshot, lambda msg: msg.sub == sub and msg.stamp.array()[0] == step)
                return torch.from_numpy(frame.data.array().copy())[0]

            # A watch checkpoint precedes the optimizer update, thus the first pause is at step 0, with the untrained model.
            await viewer.state(lambda m: m.run["state"] == "paused" and m.run["step"] == 0)
            await install(1, "live")
            initial = await read(1, 0)
            assert (await viewer.control("step", count=1)).status == "ok"
            await viewer.state(lambda m: m.run["state"] == "paused" and m.run["step"] == 1)
            updated = await read(1, 1)
            await subscribe(2, mnist._CLASS_PROBE_LOGITS_VIEW)
            # Keep the last update on hold until the late subscriber has the original offer.
            assert (await viewer.control("step", count=1)).status == "ok"
            await viewer.state(lambda m: m.run["state"] == "paused" and m.run["step"] == 2)
            torch.testing.assert_close(initial[4:], await read(2, 0))
            assert (await viewer.control("resume")).status == "ok"
            await viewer.state(lambda m: m.run["state"] == "finished" and m.run["step"] == 3)

            # A new program must import the final update. No checkpoint follows this update.
            await install(3, "late")
            final = await read(3, 3)
            torch.testing.assert_close(final[4:], await read(2, 3))
            assert not torch.equal(initial[4:], updated[4:])
            assert not torch.equal(updated[4:], final[4:])
            for step, row in ((0, initial), (1, updated), (3, final)):
                # mnist.robustness seeds its draws with seed * 1_000_003 + model step.
                generator = torch.Generator().manual_seed(1_000_003 + step)
                dx = (2 * torch.rand((), generator=generator) - 1) * mnist.ROBUST_SHIFT_MAX
                torch.testing.assert_close(row[:4], torch.tensor([pixel, label, step, dx]))
            assert (await viewer.control("run", name="caliper.stop")).status == "queued"
            assert await _close(viewer) == (w.CLOSE_GOING_AWAY, w.BYE_CANCELLED)

    run(exercise())
    assert child.proc.wait() == 0, child.output()
