---
kind: procedure
---

# Trainer Callbacks

Use `CaliperCallback` to send the scalar metrics of a trainer to Caliper Py. Install the trainer that you use in your Python environment. Caliper Py does not install a trainer. Import the callback from the module for your trainer.

The callback calls [`caliper.step(n)`](run-control-calls.md) after each optimizer update. Each logged number goes to [`caliper.series(value, name, step=n)`](view-calls.md) at the step of the log. Only the main process sends data. Use the usual [viewer attachment](script-attachment.md) for your script.

## Lightning

Add the callback to the trainer before `fit`. Use automatic optimization. This example requests one log for each two updates.

<!-- fragment: Supply a Lightning module named model and a training data loader named train_loader. -->
```python
from lightning.pytorch import Trainer
from caliper.adapters.lightning import CaliperCallback

trainer = Trainer(callbacks=[CaliperCallback()], log_every_n_steps=2)
trainer.fit(model, train_loader)
```

During `fit`, the callback also receives the metrics that Lightning sends to its loggers. In Lightning 2.5.5 the first update ends at `global_step` 1. Its default log step is 0. The callback uses each number as Lightning supplies it. With gradient accumulation, the callback forwards the logged loss once. It does not add the batch losses.

## Hugging Face Trainer

Pass the callback to `Trainer`. Set the log interval in your training arguments.

<!-- fragment: Supply a model, TrainingArguments and a training data set. -->
```python
from transformers import Trainer
from caliper.adapters.transformers import CaliperCallback

trainer = Trainer(model=model, args=args, train_dataset=data,
                  callbacks=[CaliperCallback()])
trainer.train()
```

In Transformers 4.57.1 the trainer advances `global_step` before it calls `on_step_end`. The callback uses the current `global_step` for each log. If the first log has step 10, the line starts at 10.

## Metric Names and Restarts

Both callbacks omit a metric if its name cannot serve as a view ID. Use a nonempty name of at most 63 UTF-8 bytes without a null character or `##`. The callbacks keep each valid name unchanged. Use a different name for a series by append index.

A step with no log adds no sample. After a checkpoint restore, a retained line keeps the samples before the first new log for that metric. The new sample replaces all samples at or after its step.
