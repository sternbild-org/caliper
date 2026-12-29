---
kind: procedure
---

# MNIST in Caliper and Rerun

Compare the prediction for one digit with the accuracy of the model on 64 test images. The example trains the [MNIST model](../examples/mnist.md) for eight updates. Each update sends the same test results to Caliper Web and Rerun.

## Optional Package

Use a Python environment with [Caliper Py](../introduction/installation.md), PyTorch and torchvision. Only this example needs the Rerun SDK. Version 0.47.0 took 461 MB on an Apple silicon Mac, before dependencies. Install it in that environment and [disable usage reports](https://rerun.com/docs/reference/cli#rerun-analytics) before the first run.

<!-- recipe -->
```sh
python -m pip install rerun-sdk==0.47.0
rerun analytics disable
```

## File and Live Viewer

From the repository root, start the example with a new file name. The first run downloads MNIST if the local cache lacks the data.

<!-- recipe -->
```sh
python examples/python/rerun_mnist.py lesson.rrd
```

Open the local Caliper Web page that the script prints. Press Enter in the terminal to start training. At the second prompt, leave the stream open and inspect the results. Open the file in a second terminal with `rerun lesson.rrd`.

For a live comparison, start `rerun` first. Use the local relay address of the viewer and a new file name.

<!-- recipe -->
```sh
python examples/python/rerun_mnist.py live.rrd --live rerun+http://127.0.0.1:9876/relay
```

Select step 8 on the `step` timeline in Rerun. Compare `digit` with the first row of `scores`. Each column gives the probability of one class, from 0 through 9. The column with the largest value gives the prediction. The `accuracy` curve gives the fraction of correct predictions across all 64 rows. In `classes`, the three coordinates give the probabilities of 0, 1 and 2. Press Enter again to close the streams.

## Step and Data

One call to [`caliper.step`](run-control-calls.md) sets the step for the image, scores and points. [`caliper.series`](view-calls.md) takes the same number explicitly. [`rr.set_time`](https://rerun.com/docs/data-model/timelines) sets the sequence number for all four logs on this thread. The NumPy arrays for Rerun need host memory. A copy from the GPU can make the training loop wait.

```python
--8<-- "examples/python/rerun_mnist.py:publish"
```

## Rewind and Restart

Suppose you send steps 2 and 5, then correct step 2. Caliper replaces step 2 and removes step 5 from the series. A viewer that retains the series across a script restart applies the same rule.

Rerun keeps all three rows in the same recording. A [latest-at query](https://rerun.com/docs/data-model/query-semantics) at step 2 returns the correction. At step 5 it still returns the old value. A restart with the same recording ID also keeps the old rows in a viewer that retains that recording.

For a separate pass, call `rr.disconnect()` before the rewind. Then call `start_recording` with a new file name and the same relay address. The example also does this on each script start. A [new recording ID](https://rerun.com/docs/log/shared-recordings) separates the passes in the viewer. A new path protects the old file because [`FileSink`](https://rerun.com/docs/log/sinks-and-modes) overwrites an existing file.

```python
--8<-- "examples/python/rerun_mnist.py:sinks"
```

Select the new recording in Rerun. If you need the earlier steps in that recording, send those values again before the correction.
