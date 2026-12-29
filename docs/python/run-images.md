---
kind: procedure
---

# Run Images

Use Caliper Py to add a picture to a run that your script owns. Install the tracker in the same Python environment. Both adapters leave the run open and keep your notes intact.

For a heatmap, image or points view, the adapter calls [`caliper.live_view_readback`][caliper.live_view_readback] on the in-process canvas. This option needs the [native module](native-modules.md) on macOS. The step labels the current picture. It does not select a past frame.

For a saved instrument picture, supply PNG bytes or a local path with `png=`. Both adapters keep the original PNG bytes. This option needs no canvas.

## MLflow

Open a canvas with [`caliper.offscreen()`][caliper.offscreen] before the first view call. Publish the weights with `caliper.show(model.fc1.weight, "fc1.weight")`. At step 40, pass your active MLflow run to the adapter.

```python
--8<-- "sdk/python/tests/test_tracking_images.py:mlflow"
```

MLflow adds the image to the chart for `fc1.weight` at step 40. For a saved PNG, MLflow stores the file under `caliper` in the run artifacts. The file name includes the instrument name and step.

::: caliper.adapters.mlflow.log_image

## Weights & Biases

Set `capture` to the path of the instrument PNG. Pass your active run before you commit step 40.

```python
--8<-- "sdk/python/tests/test_tracking_images.py:wandb"
```

The image appears under `caliper/Class Separation`. Its caption includes the name and step. You can still add the loss to step 40 before you commit it. Weights & Biases does not accept data for an earlier step after you advance the run.

::: caliper.adapters.wandb.log_image
