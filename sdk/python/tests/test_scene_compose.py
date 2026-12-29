"""Check the wire matrix of an entity in a camera plane."""

import torch

from caliper._scene_compose import _compose


def test_planar_scale_preserves_depth_and_leaves_translation_unscaled():
    translation = torch.tensor([[3.0], [4.0]], requires_grad=True)
    matrix, events = _compose(2, translation, rotation=None, scale=(2, 5), matrix=None)

    # The protocol stores the columns of the homogeneous matrix in sequence.
    assert matrix.tolist() == [2, 0, 0, 0, 0, 5, 0, 0, 0, 0, 1, 0, 3, 4, 0, 1]
    assert not matrix.requires_grad
    assert events == ()
