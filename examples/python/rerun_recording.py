"""Convert a Rerun MNIST probe or DNA recording to Caliper Web replay.

In a separate environment, install rerun-sdk and run `rerun analytics disable`
before the first use. See Recording Replay for the input schema and command.
"""
import argparse
from pathlib import Path

import numpy as np
import pyarrow as pa

from caliper import _wire as wire


def read_rows(reader, timeline, entities, timeline_type, static=()):
    """Join one row per entity and tick. RRD chunks can arrive in any order."""
    recording, = reader.recordings()
    rows = {}
    fixed = {}
    for chunk in reader.stream(store=recording):
        entity = chunk.entity_path
        if entity not in entities and entity not in static:
            continue
        batch = chunk.to_record_batch()
        if entity in static:
            if timeline in batch.schema.names or entity in fixed or batch.num_rows != 1:
                raise ValueError(f"Expected one static row for {entity}")
            fixed[entity] = batch.to_pylist()[0]
            continue
        if timeline not in batch.schema.names or batch[timeline].type != timeline_type:
            raise ValueError(f"{entity} needs a {timeline_type} timeline named {timeline!r}")
        # Read integers directly. Python datetime objects can lose nanoseconds.
        ticks = batch[timeline].cast(pa.int64()).to_pylist()
        for tick, row in zip(ticks, batch.to_pylist(), strict=True):
            sample = rows.setdefault(tick, {})
            if tick is None or entity in sample:
                raise ValueError(f"Missing or duplicate {timeline} value for {entity}: {tick}")
            sample[entity] = row
    if not rows:
        raise ValueError(f"No samples on {timeline!r}")
    if set(static) != fixed.keys():
        raise ValueError(f"Missing static entities: {set(static) - fixed.keys()}")
    for tick in sorted(rows):
        missing = entities - rows[tick].keys()
        if missing:
            raise ValueError(f"Missing {sorted(missing)} at {timeline} {tick}")
        yield tick, fixed | rows[tick]


def view(number, name, kind, **dimensions):
    dims = [dict(name=axis, size=size) for axis, size in dimensions.items()]
    sources = [dict(name=name, dtype="f32", dims=dims)] if dims else []
    return dict(id=number, name=name, kind=int(kind), sources=sources)


def snapshot(entry, seq, stamp, data, labels=None, classes=None):
    """Keep the frame number separate from the step in the first stamp slot."""
    spec = wire.resolve_data_view(entry, None)
    layout = wire.payload_layout(entry, spec)
    points = entry["kind"] == wire.Kind.POINTS
    shape = (*layout["extent"], 3) if points else tuple(layout["extent"])
    if data.shape != shape or (labels is not None and labels.shape != data.shape[:1]):
        raise ValueError(f"Unexpected shape for {entry['name']} at step {stamp[0]}")
    if points:
        bounds = [float(v) for axis in data.T for v in (axis.min(), axis.max())]
        limits = [float(labels.min()), float(labels.max())] if labels is not None else [0, 0]
        options = dict(points_dims=3, aux=labels, label_count=classes, stats=limits + bounds)
    else:
        options = dict(stats=[float(data.min()), float(data.max())])
    return wire.Snapshot(entry["id"], entry["name"], seq, 0, entry["kind"], spec,
                         data, axes=layout["axes"], stamp=stamp,
                         flags=wire.SNAP_AUTO_VMIN | wire.SNAP_AUTO_VMAX, **options)


def scalar(entry, stamp, value):
    # The series plot uses the absolute sample index. The scrubber uses the stamp.
    step = int(stamp[0])
    return wire.Series(entry["id"], entry["name"], step, step + 1, 0,
                       np.array([value], np.float32), stamp=stamp)


def mnist(reader, timeline):
    entities = {"/scores", "/digit", "/projection", "/accuracy"}
    for seq, (step, rows) in enumerate(read_rows(reader, timeline, entities, pa.int64()), 1):
        # Series indices are unsigned. JavaScript must also represent the total exactly.
        if step < 0 or step + 1 >= 2**53:
            raise ValueError(f"Step {step} cannot index a browser series")
        stamp = np.array([step, wire.STAMP_ABSENT], np.int64)
        tensor, = rows["/scores"]["Tensor:data"]
        fmt, = rows["/digit"]["Image:format"]
        pixels, = rows["/digit"]["Image:buffer"]
        # The probe logs a float32 luminance image. An RGBA conversion loses values.
        if tensor["names"] != ["digit", "class"] or (fmt["color_model"], fmt["channel_datatype"]) != (1, 34):
            raise ValueError("Expected digit and class axes and a float32 luminance image")
        if seq == 1:
            count, classes = tensor["shape"]
            scores = view(1, "scores", wire.Kind.HEATMAP, **dict(zip(tensor["names"], tensor["shape"])))
            digit = view(2, "digit", wire.Kind.HEATMAP, y=fmt["height"], x=fmt["width"])
            projection = view(3, "projection", wire.Kind.POINTS, digit=count)
            accuracy = view(4, "accuracy", wire.Kind.SERIES)
            yield wire.Views([scores, digit, projection, accuracy])
        values = np.asarray(tensor["buffer"], np.float32).reshape(tensor["shape"])
        image = np.frombuffer(bytes(pixels), "<f4").reshape(fmt["height"], fmt["width"])
        points = rows["/projection"]
        xyz = np.asarray(points["Points3D:positions"], np.float32)
        labels = np.asarray(points["Points3D:class_ids"], np.float32)
        rate, = rows["/accuracy"]["Scalars:scalars"]
        yield snapshot(scores, seq, stamp, values)
        yield snapshot(digit, seq, stamp, image)
        yield snapshot(projection, seq, stamp, xyz, labels, classes)
        yield scalar(accuracy, stamp, rate)


def point_radii(row):
    # Rerun can supply a single radius for the entire group.
    return np.broadcast_to(row["Points3D:radii"], len(row["Points3D:positions"]))


def dna(reader, timeline):
    """Keep local coordinates and apply the parent rotation to the combined point cloud."""
    parent = "/helix/structure"
    beads = parent + "/scaffolding/beads"
    sides = (parent + "/left", parent + "/right")
    samples = read_rows(reader, timeline, {parent, beads}, pa.duration("ns"), static=sides)
    for step, (ns, rows) in enumerate(samples):
        stamp = np.array([step, ns], np.int64)
        moving = np.asarray(rows[beads]["Points3D:positions"], np.float32)
        if step == 0:
            fixed = np.concatenate([rows[side]["Points3D:positions"] for side in sides], dtype=np.float32)
            helix = view(1, "helix", wire.Kind.POINTS, point=len(fixed) + len(moving))
            local = view(2, "beads", wire.Kind.POINTS, bead=len(moving))
            strands = view(3, "strands", wire.Kind.POINTS, point=len(fixed))
            angle = view(4, "rotation", wire.Kind.SERIES)
            yield wire.Views([helix, local, strands, angle])
            # Replay holds this first snapshot at all later steps.
            yield snapshot(strands, 1, stamp, fixed)
            radii = np.concatenate([point_radii(rows[side]) for side in sides])
        rotation, = rows[parent]["Transform3D:rotation_axis_angle"]
        if rotation["axis"] != [0, 0, 1]:
            raise ValueError("The DNA example expects a rotation about the positive z axis")
        radians = rotation["angle"]
        c, s = np.cos(radians), np.sin(radians)
        transform = np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])
        world = np.vstack((fixed, moving)) @ transform.T
        color = np.concatenate((radii, point_radii(rows[beads])), dtype=np.float32)
        yield snapshot(helix, step + 1, stamp, world.astype(np.float32), color)
        yield snapshot(local, step + 1, stamp, moving)
        yield scalar(angle, stamp, radians)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--sequence", help="MNIST sequence timeline")
    mode.add_argument("--rank-time", help="DNA duration timeline in nanoseconds")
    args = parser.parse_args()

    from rerun.chunk import RrdReader

    reader = RrdReader(str(args.input))
    frames = mnist(reader, args.sequence) if args.sequence is not None else dna(reader, args.rank_time)
    # Validate the entire input before creation. An existing file stays intact.
    payload = b"".join(wire.encode(frame, minor=wire.MINOR_3_2) for frame in frames)
    with args.output.open("xb") as output:
        output.write(payload)


if __name__ == "__main__":
    main()
