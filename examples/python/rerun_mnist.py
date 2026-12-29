"""Send one MNIST update to Caliper and Rerun at the same step.

>>> from unittest.mock import MagicMock, call, patch
>>> caliper, rr = MagicMock(), MagicMock()
>>> digit, scores, labels, accuracy = (MagicMock() for _ in range(4))
>>> with patch.dict("sys.modules", caliper=caliper, rerun=rr):
...     for step in (2, 5, 2):
...         publish(step, digit, scores, labels, accuracy)
>>> caliper.step.call_args_list == [call(n) for n in (2, 5, 2)]
True
>>> caliper.series.call_args_list == [call(accuracy, "accuracy", step=n) for n in (2, 5, 2)]
True
>>> rr.set_time.call_args_list == [call("step", sequence=n) for n in (2, 5, 2)]
True
"""


# --8<-- [start:publish]
def publish(step, digit, scores, labels, accuracy):
    import rerun as rr

    import caliper

    # Each point gives the probabilities of classes 0, 1 and 2 for one test digit.
    points = scores[:, :3].contiguous()
    caliper.step(step)
    caliper.show(digit, "digit", cmap="greys")
    caliper.show(scores, "scores")
    caliper.points(points, labels=labels, name="classes", classes=10)
    caliper.series(accuracy, "accuracy", step=step)

    rr.set_time("step", sequence=step)
    rr.log("digit", rr.Image(digit.cpu().numpy()))
    rr.log("scores", rr.Tensor(scores.cpu().numpy(), dim_names=["digit", "class"]))
    rr.log("classes", rr.Points3D(points.cpu().numpy(), class_ids=labels.cpu().numpy()))
    rr.log("accuracy", rr.Scalars(accuracy.reshape(1).cpu().numpy()))
# --8<-- [end:publish]


# --8<-- [start:sinks]
def start_recording(path, live):
    import uuid

    import rerun as rr

    rr.init("MNIST", recording_id=uuid.uuid4(), spawn=False)
    rr.set_log_time_enabled(False)
    sinks = [rr.FileSink(path)]
    if live:
        sinks.append(rr.GrpcSink(live))
    rr.set_sinks(*sinks)
# --8<-- [end:sinks]


def run():
    import argparse
    from itertools import islice
    from pathlib import Path

    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("path", type=Path, help="New RRD file")
    parser.add_argument("--live", help="Rerun Viewer or relay URL")
    args = parser.parse_args()
    if args.path.exists():
        parser.error("Choose a new file to keep the previous recording.")

    try:
        import rerun as rr
    except ModuleNotFoundError as error:
        if error.name != "rerun":
            raise
        raise SystemExit("This example needs Rerun. Run python -m pip install rerun-sdk==0.47.0") from None

    import torch

    import caliper
    from caliper.examples.mnist import (
        DEFAULT_DATA_DIR,
        MNIST_MEAN,
        MNIST_STD,
        Net,
        load_mnist,
        resolve_device,
    )

    # Use the MNIST demo seed and batch size. Compare the same test batch after each update.
    torch.manual_seed(1)
    device = resolve_device("auto")
    train, test, _ = load_mnist(DEFAULT_DATA_DIR, batch_size=64, test_batch_size=64)
    images, labels = next(iter(test))
    digit = images[0, 0] * MNIST_STD[0] + MNIST_MEAN[0]
    images, labels = images.to(device), labels.to(device)
    model = Net().to(device)
    optimizer = torch.optim.Adadelta(model.parameters())

    with caliper.serve(control=False):
        input("Open Caliper Web, then press Enter to train. ")
        start_recording(args.path, args.live)
        try:
            for step, (batch, target) in enumerate(islice(train, 8), start=1):
                model.train()
                optimizer.zero_grad()
                loss = torch.nn.functional.nll_loss(model(batch.to(device)), target.to(device))
                loss.backward()
                optimizer.step()

                model.eval()
                with torch.no_grad():
                    scores = model(images).exp()
                    accuracy = (scores.argmax(1) == labels).float().mean()
                    publish(step, digit, scores, labels, accuracy)
            caliper.flush()
        finally:
            rr.disconnect()
        input("Inspect step 8, then press Enter to close Caliper Web. ")


if __name__ == "__main__":
    run()
