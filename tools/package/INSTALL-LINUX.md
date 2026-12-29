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

The wheels do not include the MNIST images and labels. For an offline first run, download the four data files from the TorchVision mirror. Use curl and gzip in the extracted release folder.

```sh
(
  set -e
  mkdir -p mnist-data/MNIST/raw
  cd mnist-data/MNIST/raw
  for name in train-images-idx3-ubyte train-labels-idx1-ubyte \
              t10k-images-idx3-ubyte t10k-labels-idx1-ubyte
  do
    curl -fL "https://ossci-datasets.s3.amazonaws.com/mnist/$name.gz" -o "$name.gz"
    gzip -d "$name.gz"
  done
)
```

Copy `mnist-wheels` and `mnist-data` into the extracted release folder on the offline computer. Make sure that Python 3.12 is on `PATH`. From the extracted folder, run this command instead of the first command.

```sh
UV_OFFLINE=1 UV_PYTHON_DOWNLOADS=never UV_FIND_LINKS="$PWD/mnist-wheels" \
  sh install.sh --demos mnist
```

If you interrupt the first installation, repeat the offline command. If uv reports that the `venv` folder already exists, move the incomplete environment to a backup folder. Use these commands only for a new installation at the default prefix.

```sh
runtime="$HOME/.local/share/caliper"
backup=$(mktemp -d "$runtime/unfinished.XXXXXXXX") &&
  mv "$runtime/venv" "$backup/venv"
```

After the move succeeds, repeat the offline command from the extracted release folder.

For an offline run, set the data folder in the terminal that starts Caliper. Use the folder that contains `MNIST/raw`.

```sh
export CALIPER_MNIST_DATA_DIR="$PWD/mnist-data"
```

Start the application from your desktop session.

```sh
"$HOME/.local/bin/caliper"
```

Open **Demos**, select **MNIST**, then select **Launch**. Caliper opens Class Separation, and no run starts. The run bar shows **Run Not Started**.

Select **Run** in the page bar to start the stock training script. Use the instrument tabs to inspect Decision Boundary, Digit Occlusion, Spatial Robustness and Stroke Evidence.

If the login shell does not include the command folder in `PATH`, the installer adds a marked block to its profile. Use `--no-modify-path` to skip this step. To repeat only this step, run `sh "$HOME/.local/share/caliper/install.sh" --cli-only`. Replace `$HOME/.local` with your prefix if necessary.

If the shell cannot report its path, the installer prints the folder to add to `PATH`. It leaves the profile intact.

To upgrade, close Caliper. Extract the new archive in a separate folder. Run the same installation command from that folder with the same prefix.

An upgrade removes obsolete recorded files inside the prefix and keeps the record for files in linked folders outside it. It keeps your own files in the same folders. If the installation has no record, the first upgrade keeps the old files except for the previous Caliper wheel.

To repair the private runtime, run the installed script with `--runtime-only`. The installation record must name exactly one Caliper wheel, and that file must exist. Without a record, the wheels folder must contain exactly one Caliper wheel.

## Removal

Run `sh "$HOME/.local/share/caliper/install.sh" --uninstall` to remove the default installation. For another prefix, use its installed script.

The installer removes its profile block and the recorded files inside the prefix. A symbolic link to a folder outside the prefix does not extend the removal. The record includes the private runtime folders and package files that you edit. The installer keeps other wheels and commands.

The installer keeps user data. Add `--purge` to delete the Caliper data folder and all its contents, including imported files.

If the installation has no record, install the same release again at the same prefix. Then run the removal command.
