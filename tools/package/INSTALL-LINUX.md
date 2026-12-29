# Caliper Desktop for Linux

The Linux aarch64 package targets the NVIDIA GB10. Use an Xorg session on the desktop. The NVIDIA driver must support CUDA 13.2 and Vulkan. The Vulkan device must support host memory import and presentation to the Xorg display.

Extract the archive. Open a terminal in the extracted folder. The installer uses `~/.local` unless you select another writable folder with `--prefix`.

```sh
sh install.sh --demos mnist
```

The installer puts Caliper and its command tools in the bin folder of the prefix. It installs a private Python 3.12 runtime under share/caliper. The MNIST option installs the CUDA versions of PyTorch and TorchVision. The first installation with MNIST needs network access unless you supply the wheels below. The first run also needs the MNIST data set.

**Offline installation.** A local uv cache can lack the index entries for the CUDA dependencies. On a Linux aarch64 computer with network access, use Python 3.12 and pip. Open the extracted release folder. Download the wheels for all packages in `share/caliper/requirements.lock`. Add the two CUDA wheels below and all their dependencies to the same folder.

```sh
mkdir mnist-wheels
python3.12 -m pip download --only-binary=:all: --dest mnist-wheels \
  --require-hashes -r share/caliper/requirements.lock
python3.12 -m pip download --only-binary=:all: --dest mnist-wheels \
  --index-url https://download.pytorch.org/whl/cu132 \
  'torch==2.15.0+cu132' 'torchvision==0.29.1+cu132'
```

Copy `mnist-wheels` into the extracted release folder on the offline computer. Make sure that Python 3.12 is on `PATH`. From the extracted folder, run this command instead of the first command.

```sh
UV_OFFLINE=1 UV_PYTHON_DOWNLOADS=never UV_FIND_LINKS="$PWD/mnist-wheels" \
  sh install.sh --demos mnist
```

Start the application from your desktop session.

```sh
"$HOME/.local/bin/caliper"
```

Open **Demos**, select **MNIST**, then select **Launch**. Caliper opens Class Separation, and no run starts. The run bar shows **Run Not Started**.

Select **Run** in the page bar to start the stock training script. Use the instrument tabs to inspect Decision Boundary, Digit Occlusion, Spatial Robustness and Stroke Evidence.

To upgrade, close Caliper. Extract the new archive in a separate folder. Run the same installation command from that folder with the same prefix.
