"""Shared training fixture for the live, in-process and network benchmarks.

The comparison in README-net.md uses N-standin-nonblocking-mps-1024.txt.
Keep its model, seed, 64-image batches, Adam settings and weight update
identical across transports. Each process owns its model and tensors.
"""

import torch
import torch.nn as nn
import torch.nn.functional as F


# Four classes select the quadrants of a 28 by 28 image. Two pooling
# stages leave seven pixels per side at the first linear layer.
class TinyCNN(nn.Module):
    def __init__(self, classes: int = 4):
        super().__init__()
        self.conv1 = nn.Conv2d(1, 8, 3, padding=1)
        self.conv2 = nn.Conv2d(8, 16, 3, padding=1)
        self.fc1 = nn.Linear(16 * 7 * 7, 64)
        self.fc2 = nn.Linear(64, classes)

    def forward(self, x):
        x = F.max_pool2d(F.relu(self.conv1(x)), 2)
        x = F.max_pool2d(F.relu(self.conv2(x)), 2)
        return self.fc2(F.relu(self.fc1(x.flatten(1))))


def make_batch(n, device):
    labels = torch.randint(0, 4, (n,), device=device)
    cy = 7.0 + 14.0 * (labels // 2).float() + torch.randn(n, device=device) * 2
    cx = 7.0 + 14.0 * (labels % 2).float() + torch.randn(n, device=device) * 2
    g = torch.arange(28, device=device, dtype=torch.float32)
    yy = (g[None, :, None] - cy[:, None, None]) ** 2
    xx = (g[None, None, :] - cx[:, None, None]) ** 2
    img = torch.exp(-(yy + xx) / 18.0) + 0.15 * torch.randn(n, 28, 28, device=device)
    return img[:, None], labels


class Workload:
    def __init__(self, device, size):
        torch.manual_seed(0)
        self.device = torch.device(device)
        self.model = TinyCNN().to(self.device)
        self.opt = torch.optim.Adam(self.model.parameters(), lr=1e-3)
        self.W = torch.randn(size, size, device=self.device)

    def step(self):
        x, y = make_batch(64, self.device)
        loss = F.cross_entropy(self.model(x), y)
        self.opt.zero_grad(set_to_none=True)
        loss.backward()
        self.opt.step()
        self.W.add_(0.001)
        return loss

    def sync(self):
        if self.device.type == "mps":
            torch.mps.synchronize()
