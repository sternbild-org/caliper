"""Expose the notebook widget, stream listener and hub connection."""

from __future__ import annotations

# CSS pixels for the complete view, as in sdk/js/elements.json.
_DEFAULT_VIEW_HEIGHT = 320


def widget(name: str, kind: str | None = None, *, height: int = _DEFAULT_VIEW_HEIGHT):
    """Show the live view `name` in a notebook cell, as an anywidget widget.

    The widget reads the WebSocket stream of the server directly, not the message channel of the
    notebook, so it keeps updating while a cell runs. It is an ipywidgets widget, so `HBox` and
    `VBox` lay several out together.

    When no server runs, `widget()` starts one with [`serve`][caliper.serve]. Without anywidget
    installed, the call raises `ImportError` and names the extra `caliper[notebook]`.

    Args:
        name (str): The view to show. The widget may be created before the first call of the view.
        kind (str | None): `"series"`, `"heatmap"`, `"image"`, `"points"`, `"histogram"` or
            `"scene"`. `None` takes the kind from the stream.
        height (int): Height of the whole widget, header included, in CSS pixels.

    Returns:
        CaliperWidget: The widget, with the traits and the `on_select` method listed below.

    Raises:
        ValueError: When `name` is not a non-empty string or `kind` is unknown.
        ImportError: When anywidget is not installed.
    """
    from ._widget import widget as _widget
    return _widget(name, kind, height=height)


def serve(port: int = 0, *, control: bool = True):
    """Start the stream server of this process, print its link, and return the server.

    The link is `http://127.0.0.1:<port>/?token=<token>`. A viewer on this machine that opens it
    watches the run: the browser page, the notebook widget or Caliper App. It receives the views and
    can select, and it changes nothing in the run. A second call while the server runs returns the
    same server. [`close`][caliper.close] stops it.

    When `CALIPER_RUN_LINK_FILE` names a file, `serve` prints nothing. It writes a link with the right
    to control the run into that file, which only you can read (mode 0600). The output of a
    [managed run](../agents/managed-runs.md) is a log, thus `serve` prints no link there, and
    [`watch`][caliper.watch] writes the file.

    The server listens on 127.0.0.1 only and makes two new random tokens, one to watch the run and
    one to control it. While it listens, it writes a JSON file in the `streams/` subfolder of the
    Caliper data folder (`$CALIPER_DATA_DIR` when set, see
    [Environment](../reference/folders-and-environment.md)). The file has mode 0600 in a folder of
    mode 0700. It holds the pid, the machine name, the session id, the script name, the start time,
    the port, the stream link with the right to control, `control` and the view names. The server
    rewrites the file when the views change.

    Caliper App lists the stream from this file when you press F4, so it attaches with
    control and without a pasted link. `close()` removes the file, and the next listing of the app
    removes the file of a killed script. A file that cannot be written leaves the server running, and
    the printed link still attaches to watch.

    The server is one more route. Every view call is offered to it. A view takes a snapshot for
    it only while a viewer subscribes to that view, once for each data view that its
    subscriptions ask for. The route computes the snapshot on the device of the tensor and queues a
    non-blocking copy into pinned host memory. The call does not wait for the device
    ([Non-Blocking Training](network-streaming.md#non-blocking-training)).

    Args:
        port (int): TCP port on 127.0.0.1. 0 lets the system choose a free port.
        control (bool): Whether a viewer with the right to control may pause the run, change
            parameters and run actions ([Controls](run-control-calls.md#controls)). `False` refuses
            them from every viewer, also through a hub.

    Returns:
        NetServer: The running server. It works as a context manager that closes it.
    """
    from ._net import serve as _serve
    return _serve(port, control=control)


def connect(url: str | None = None):
    """Stream every view of this process, as a producer, to a `caliper serve` hub on this machine.

    The call returns the connection. [Hub Setup](stream-links.md#hub-setup) explains the hub.

    `connect()` returns at once and never blocks the training loop, because the native sender
    connects in the background. When the hub cannot be reached or the connection drops, the
    sender tries again after 0.5 seconds and doubles the wait up to 30 seconds. It proposes the
    session id that the hub assigned, so the hub resumes the session. It stops when the hub ends
    the connection with BYE `replaced`.

    The views reach the hub through the same calls as for [`serve`][caliper.serve]. A view takes
    a snapshot for the hub only while a viewer of the hub watches it. The `caliper` package keeps one
    producer per process, so `serve()` and `connect()` in one script share it, and every view
    call reaches both. [`close`][caliper.close] ends the connection as well.

    Args:
        url (str | None): The stream URL of the hub with its token,
            `ws://127.0.0.1:<port>/v3/stream?token=<token>`, or the link `url` of its hub file.
            The link that the hub prints only watches, and the hub refuses it here. `None` reads
            `CALIPER_HUB_URL`, then the hub file: `CALIPER_HUB_FILE`, or `hub.json` in the
            app-data folder (`~/Library/Application Support/Caliper/hub.json` on macOS).

    Returns:
        HubConnection: The connection to the hub.

    Raises:
        ValueError: When the URL has no token or names a host other than 127.0.0.1 or localhost.
        RuntimeError: When no URL is given and no hub file can be read, or when the native sender
            (`caliper._netio`) is not built.
    """
    from ._net import connect as _connect
    return _connect(url)
