"""Use log_image to add Caliper pictures to an active Weights & Biases run."""

__all__ = ["log_image"]

import wandb

from ._image import Png, run_image


def log_image(run, name: str, *, step: int, png: Png | None = None) -> None:
    """Log an image and leave the step open for other metrics.

    Args:
        run: The active Weights & Biases run.
        name: The instrument or view name for the picture.
        step: A run step that the script has yet to commit.
        png: Original PNG bytes or a local file path. Omit this argument to
            capture the entire offscreen canvas.
    """
    with run_image(name, step, png) as image:
        picture = wandb.Image(image, caption=f"{name} (step {step})")
        run.log({f"caliper/{name}": picture}, step=step)
