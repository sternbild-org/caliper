"""The row-by-row transform of the training script equals the product form of the affine expansion."""
import pytest

torch = pytest.importorskip("torch")

from caliper import _eval_expand


def test_affine_rows_equal_the_product_form_on_a_small_grid():
    torch.manual_seed(0)
    x = torch.rand(1, 1, 28, 28)
    dx, dy, angles = [-3.0, 1.5], [0.0, 3.0], [-30.0, 12.0]
    fill = -0.4242
    product = _eval_expand._affine(x, dx, dy, angles, fill)[1:]
    triples = [(a, b, c) for a in dx for b in dy for c in angles]
    rows = _eval_expand.affine_rows(x.repeat(len(triples), 1, 1, 1), triples, fill)
    assert torch.equal(rows, product)


def test_affine_rows_transform_each_row_by_its_own_triple():
    side = 28
    image = torch.zeros(2, 1, side, side)
    image[0, 0, 14, 10] = 1.0
    image[1, 0, 14, 10] = 1.0
    moved = _eval_expand.affine_rows(image, [(3.0, 0.0, 0.0), (0.0, 0.0, 0.0)], 0.0)
    # A whole-pixel map samples pixel centers, so a lit pixel stays 1 but for the rounding of its sample
    # position. affine_grid and grid_sample round a normalized coordinate at most 14 times by eps / 2, and one
    # coordinate unit is half the canvas, which is the image padded by half its side on each side. The bilinear
    # weight falls by the position error of each of the 2 axes, in each of the 2 resamples (rotation and shift).
    half_canvas = (side + 2 * (side // 2)) / 2
    rounding = 2 * 2 * half_canvas * 14 * torch.finfo(image.dtype).eps / 2
    assert moved[0, 0, 14, 13] == pytest.approx(1.0, rel=0, abs=rounding)
    assert moved[1, 0, 14, 10] == pytest.approx(1.0, rel=0, abs=rounding)
