"""Run the MNIST example with a switch for updates to the model weights."""
from torch.optim.optimizer import register_optimizer_step_pre_hook

import caliper
from caliper.examples import mnist


def main():
    train = caliper.param("train", True)

    def hold_weights(optimizer, args, kwargs):
        if not train.value:
            # Adadelta skips parameters without gradients. The watch checkpoint
            # and the probe still run, even when a GPU program needs more steps.
            optimizer.zero_grad(set_to_none=True)

    with register_optimizer_step_pre_hook(hold_weights):
        return mnist.main()


if __name__ == "__main__":
    raise SystemExit(main())
