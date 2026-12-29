"""Use log_image to add Caliper pictures to an active MLflow run."""

__all__ = ["log_image"]

from pathlib import Path

from mlflow import MlflowClient

from ._image import Png, run_image


def log_image(run, name: str, *, step: int, png: Png | None = None) -> None:
    """Log a view at a run step or copy a saved PNG to the run artifacts.

    Args:
        run: The active MLflow run.
        name: The view ID or the name of the instrument in the PNG.
        step: The run step for the picture.
        png: Original PNG bytes or a local file path. Omit this argument to
            read the named view from the in-process canvas.
    """
    client = MlflowClient()
    with run_image(name, step, png) as image:
        if isinstance(image, Path):
            client.log_artifact(run.info.run_id, str(image), artifact_path="caliper")
        else:
            client.log_image(run.info.run_id, image, key=name, step=step)
