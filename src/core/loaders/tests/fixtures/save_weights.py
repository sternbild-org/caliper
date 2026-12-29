"""Recreate weights.safetensors with PyTorch and safetensors for the native loader test."""

from pathlib import Path

import torch
from safetensors.torch import save_file


def save_weights(path):
    model = torch.nn.Sequential(torch.nn.Linear(3, 2))
    with torch.no_grad():
        model[0].weight.copy_(torch.tensor([[1.25, -0.0, 3.5], [-2.0, 0.125, 4.0]]))
        model[0].bias.copy_(torch.tensor([-0.5, 2.0]))

    # Persistent buffers exercise the other element types in the same state dictionary.
    model.register_buffer("mask", torch.tensor([True, False]))
    model.register_buffer("half_scale", torch.tensor([1.0, -2.0], dtype=torch.float16))
    model.register_buffer("scale", torch.tensor([1.0, -3.0], dtype=torch.bfloat16))
    model.register_buffer("mean", torch.tensor(0.125, dtype=torch.float64))
    for bits in (8, 16, 32, 64):
        model.register_buffer(f"i{bits}", torch.tensor([-2, 1], dtype=getattr(torch, f"int{bits}")))
        model.register_buffer(f"u{bits}", torch.tensor([0, 2**bits - 1], dtype=getattr(torch, f"uint{bits}")))

    save_file(model.state_dict(), path)


if __name__ == "__main__":
    save_weights(Path(__file__).with_name("weights.safetensors"))
