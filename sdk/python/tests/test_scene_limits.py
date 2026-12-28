"""Check the resource limit of an RGB texture on a scene mesh."""

import pytest
import torch

from caliper import _wire
from caliper._scene_limits import _check_resource_limits
from caliper._scene_records import _Spec


def test_mesh_texture_limit_includes_the_alpha_channel(monkeypatch):
    texture = torch.zeros(2, 3, 3, dtype=torch.uint8)
    mesh = _Spec(_wire.PART_MESH, torch.zeros(3, 3), None, None, 0, None, None, {},
                 extra={"texture": texture})

    # The mesh resource stores one RGBA8 texel for each RGB pixel.
    rgba_bytes = texture.shape[0] * texture.shape[1] * 4
    monkeypatch.setattr(_wire, "RESOURCE_TEXTURE_VERSION_MAX_BYTES", rgba_bytes)
    _check_resource_limits(mesh)
    monkeypatch.setattr(_wire, "RESOURCE_TEXTURE_VERSION_MAX_BYTES", rgba_bytes - 1)
    with pytest.raises(ValueError):
        _check_resource_limits(mesh)
