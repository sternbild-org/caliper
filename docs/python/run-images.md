---
kind: procedure
---

# Run Images

Use Caliper Py to add a picture to a run that your script owns. Install the tracker in the same Python environment. The adapter leaves the run open and keeps your notes intact.

## MLflow

Open a canvas with [`caliper.offscreen()`][caliper.offscreen] before the first view call. Publish the weights with `caliper.show(model.fc1.weight, "fc1.weight")`. At step 40, pass your active MLflow run to the adapter.

```python
--8<-- "sdk/python/tests/test_tracking_images.py:mlflow"
```

MLflow adds the image to the chart for `fc1.weight` at step 40. The adapter reads the current heatmap, image or points view with [`caliper.live_view_readback`][caliper.live_view_readback]. The step labels the picture. It does not select a past frame.

For a saved instrument picture, supply PNG bytes or a local path with `png=`. MLflow stores the original file under `caliper` in the run artifacts. The file name includes the instrument name and step. This option needs no canvas.

::: caliper.adapters.mlflow.log_image
