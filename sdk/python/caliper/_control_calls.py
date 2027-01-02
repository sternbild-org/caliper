"""Run the public control calls against the active controls of the script."""

from __future__ import annotations

import caliper
from caliper._controls_selection import ItemSpace
from caliper._controls_types import _DEFAULT_CONTROLS_HEIGHT, Param


def step(step=None) -> None:
    """Mark the checkpoint of the training loop, where the controls change the script.

    Call it once per step, on the training thread, between two steps. It is the only place where
    the controls change the script. There it sets the parameter values that viewers changed, runs
    the actions they asked for in the order they asked, and waits while a viewer has paused the
    run.

    The checkpoint belongs to the step whose data the script sent before the call. The next step
    begins when the call returns. Thus a run that waits here shows the step of its newest data, and
    an evaluation that it answers here has the step of the weights. A run is at step 0 before its
    first call returns.

    A waiting `step()` returns in these cases:

    - A viewer resumes the run or asks for a number of single steps.
    - The last control route closes.

    A viewer can reconnect while the run stays paused. A disconnect alone does not resume the run.

    While it waits, it still sets values and runs actions as they arrive. Ctrl-C, or the
    interrupt of a notebook, ends the wait with `KeyboardInterrupt`, and the run is no longer
    paused afterward. Right before it waits, it sends the snapshots and series values of the step
    where it paused. The step that ends in a wait takes one snapshot of each view that the script
    calls in it, whatever the rate of the view. The run state goes to each viewer after them, so a
    view that reads `paused` already shows that step ([What a viewer may rely
    on](../reference/run-control-messages.md#what-a-viewer-may-rely-on-when-a-run-pauses)). A pause
    can also arrive after the views of the step. The checkpoint then reads the sources of
    [`offer`][caliper.offer] again. A tensor that the script passed to a view call cannot be read
    again. Its view shows the newest snapshot, which can be up to N - 1 steps old, where N is the
    number of steps between passes ([Views of a Held
    Run](tensor-views.md#views-of-a-held-run)).

    With nothing waiting, a call only counts the step and reads one flag. While the run runs and
    a server is open, the first call after each second also sends the step number to the viewers.

    Before the first `step()` of the script, viewers can change parameters, which then take
    effect at once. They cannot pause the run, and actions wait for the first checkpoint.

    Args:
        step (int | None): The number of the step that begins when the call returns, thus the data
            after the call has it. `None` adds 1 to the present number.
    """
    caliper._before_step(step)
    caliper._CTL.begin_step(step)


def _before_step(step=None) -> None:
    """The checkpoint at the end of the present step: the controls, the wait of a paused run and the
    GPU programs. The count stays, thus each of them has the step of the data that the script sent.
    ``Controls.begin_step`` counts when the script goes on. ``step`` is the number that the script
    gives to the next step."""
    c = caliper._CTL
    service = c.intervention_service
    if service is not None and service.executor.preparing_source:
        return
    control_work = False
    if caliper._programs.ACTIVE:
        actions_before = c.counters["actions_run"]
        interp_service = c.interpretation_service
        had_work = c.busy and (
            c.holds_next()
            or bool(c.queue)
            or (interp_service is not None and interp_service.pending)
        )
        c.before_step(step)
        control_work = had_work or c.counters["actions_run"] != actions_before
    else:
        c.before_step(step)
    if caliper._programs.ACTIVE:                                       # GPU programs (caliper._programs)
        caliper._programs.at_step(c.n, control_work=control_work)


def finish() -> None:
    """Hold a managed model at its final step until the app stops it.

    Call this on the training thread, after the last update and before explicit watch or stream
    cleanup. In a standalone script, return immediately.
    The next close sends the final data before a normal goodbye.

    A viewer gets the data of the final step before the finished state. A view of a value that the
    script passes to `show`, `points` or `histogram`, or that `watch` gets from a hook, keeps the
    step of its newest frame, which in a run without a pace can be up to N - 1 steps before the end,
    where N is the number of steps between passes ([Views of a Held
    Run](tensor-views.md#views-of-a-held-run)).
    """
    from . import _managed
    managed = _managed.current()
    if managed is not None:
        managed.finish()


def pause() -> bool:
    """Pause the run at the next [`step`][caliper.step], as the Pause button of a viewer does.

    Use it for example when the loss stops being finite. A viewer resumes the run. When no stream
    server runs, no viewer could resume it. The call then does nothing and warns with a
    `RuntimeWarning`. If the server has no controller, the run waits for one.
    You can interrupt the wait with Ctrl+C.

    Returns:
        bool: `True` when the run is paused, `False` when no stream server runs.
    """
    return caliper._CTL.pause()


def param(name: str, value, *, min=None, max=None, log=False, choices=None, help=None) -> Param:
    """Register a parameter that viewers can change while the script runs.

    ```python
    lr = caliper.param("lr", 1e-3, min=1e-5, max=1e-1, log=True, help="learning rate")
    for batch in loader:
        caliper.step()
        for group in opt.param_groups:
            group["lr"] = lr.value
    ```

    The type of the value sets the type of the parameter:

    | `value` | Type | A viewer shows |
    |---|---|---|
    | `bool` | `boolean` | A toggle |
    | `int` | `integer` | A slider or a field |
    | `float` | `number` | A slider or a field |
    | `str`, with `choices` | `choice` | A menu |
    | `str`, without `choices` | `text` | A text field |

    A value from a viewer is checked and clamped. A number or an integer is clamped to `min` and
    `max`, an integer must be a whole number, and a choice must be one of `choices`. A `text`
    parameter holds valid UTF-8 without NUL within the wire protocol text limit. The value
    reaches `Param.value` at the next [`step`][caliper.step], or at once before the first `step()`
    of the script. When a viewer sends several values before a `step()`, the last one wins.
    Registering a name again replaces the parameter. A script has at most 64 parameters.

    Args:
        name (str): 1 to 63 bytes. Registering a name again replaces the parameter.
        value (bool | int | float | str): The first value. Its type sets the type of the parameter.
        min (int | float | None): The lower end of the range of a number or an integer. A value
            from a viewer is clamped to it.
        max (int | float | None): The upper end of the range of a number or an integer. A value
            from a viewer is clamped to it.
        log (bool): Draw the slider on a log scale. Needs `min` greater than 0 and `max`.
        choices (Sequence[str] | None): The choices of a `str` value, 1 to 64.
        help (str | None): A tooltip, at most 1,024 bytes.

    Returns:
        Param: The registered parameter. Read its `value` in the loop.

    Raises:
        ValueError: When an argument is invalid or out of range, such as `log` without `min` and
            `max`, a `value` outside `min` and `max`, an invalid `text` value, or more than 64
            parameters.
        TypeError: When `value` has an unsupported type.
    """
    return caliper._CTL.param(name, value, min=min, max=max, log=log, choices=choices, help=help)


def action(name: str, fn=None, *, help=None):
    """Register a function that viewers can run, as an action.

    ```python
    @caliper.action("save checkpoint", help="saves the model's weights")
    def save_checkpoint():
        torch.save(model.state_dict(), "checkpoint.pt")
        return "saved checkpoint.pt"
    ```

    `caliper.action(name, fn)` registers `fn`, a function without arguments. `caliper.action(name)`
    does the same as a decorator. A request of a viewer runs the function at the next
    [`step`][caliper.step], on the training thread, after the parameter values are set. Requests
    run one at a time in the order they arrived. A request for an action that already waits joins
    that run.

    The text that `fn` returns goes back to the viewer that asked, cut to 1,024 bytes. An
    exception goes back to that viewer with its message and appears in the script as a
    `RuntimeWarning`. It does not stop the loop. A request that no `step()` has run within 10
    minutes fails with a time-out. A script has at most 64 actions, and registering a name again
    replaces the action.

    Args:
        name (str): The name of the action, 1 to 63 bytes.
        fn (Callable[[], object] | None): The function to run. `None` returns a decorator.
        help (str | None): A tooltip, at most 1,024 bytes.

    Returns:
        Action: The registered action, or a decorator that returns it when `fn` is `None`.

    Raises:
        ValueError: When `name` is not 1 to 63 bytes, or when there are more than 64 actions.
        TypeError: When `fn` is not callable.
    """
    if fn is None:
        return lambda f: caliper._CTL.action(name, f, help=help)
    return caliper._CTL.action(name, fn, help=help)


def items(space: str, details=None) -> ItemSpace:
    """Register the item space `space` for linked selection, with optional details.

    ```python
    caliper.items("eval", details={"class": eval_labels})
    caliper.points(z, eval_labels, "embedding", classes=10, items="eval")
    caliper.show(probabilities, "predictions", items="eval")
    ```

    An item space is a set of items numbered from 0 that several views index, such as the samples
    of an evaluation set. A view names the item space of its item axis with `items=`, a keyword of
    `show`, `points`, `series` and `offer`:

    | Call | `items="eval"` names the space of |
    |---|---|
    | `show` | Its rows: the first dimension, or the first of `dims` |
    | `points` | Its points: the point dimension |
    | `series` | Its index, the number of values appended before each value |
    | `offer` | The first dimension of each source, or the point dimension of points |

    `items={"sample": "eval"}` names the dimensions of `dims` instead. A histogram has no item
    axis. A selection made on an axis with an item space highlights the same items in every view
    of the session that names the space: the points, the rows of a heatmap and markers on a
    series. A call without `items=` has no extra cost.

    `details` gives a viewer a few fields of the selected items, shown in a small table under the
    view where the selection was made. It is one of two forms:

    - A mapping `{field: sequence}` indexed by item id, copied to the host once, at the call.
    - A function `fn(ids)` that returns `{field: values}` in the order of `ids`, or one dict per
      item.

    The function runs on the thread `caliper.details`, never on the training thread, and has 2
    seconds. At script exit, the package starts no new details call and waits for the call in
    progress with no time limit. A function that never returns keeps the process alive until a stop
    of a managed run sends `SIGTERM` and `SIGKILL`. The function must read only data that the loop
    does not change in place, such as labels or arrays that the script computed before. Details
    cover the first 32 selected items and at most 16 fields. Each value is a number, a string of at
    most 256 bytes, a boolean or `None`.

    A session has at most 16 item spaces. Python code also receives each select event through
    `server.on_event`, `server.events()`, `widget.selection` and `on_select`. Its `detail` has
    `space` and `items` too.

    Args:
        space (str): The name of the item space, 1 to 63 bytes.
        details (dict | Callable[[Sequence[int]], object] | None): The details of the selected
            items, in one of the two forms above.

    Returns:
        ItemSpace: The item space, with the current selection and the calls to change it.

    Raises:
        ValueError: When a name is invalid, a details column has too many fields, or the session
            would have more than 16 item spaces.
        TypeError: When `details` is neither a mapping nor a function.
    """
    return caliper._CTL.items(space, details)


def controls(*, height: int = _DEFAULT_CONTROLS_HEIGHT):
    """Show the run controls, parameters and actions of the script in a notebook widget.

    The widget is like [`widget`][caliper.widget]. It shows the run state, the Pause, Resume and
    Step buttons, every parameter and every action of the script, and the result of the last
    action it ran. It reads the stream directly, so it works while a cell runs, and it starts
    [`serve`][caliper.serve] when no server runs. Its traits are `src` and `height`. The header of
    every view widget also shows the run state.

    The trait `src` holds a link that only watches the script, because a notebook file can store the
    traits of its widgets. The kernel gives the panel the right to control in a message that no
    notebook file stores.

    A build whose browser assets lack the module of the panel, `caliper-controls-widget.js`,
    warns and shows a note in its place. The call needs the notebook extra `caliper[notebook]`.

    Args:
        height (int): Height of the whole panel in CSS pixels.

    Returns:
        anywidget.AnyWidget: The controls panel.
    """
    from ._widget import controls as _controls_widget
    return _controls_widget(height=height)
