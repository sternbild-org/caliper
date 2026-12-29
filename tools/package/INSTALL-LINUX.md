# Caliper Desktop for Linux

The Linux aarch64 package targets the NVIDIA GB10. Use an Xorg session on the desktop. The NVIDIA driver must support CUDA 13.2 and Vulkan. The Vulkan device must support host memory import and presentation to the Xorg display.

Extract the archive. Open a terminal in the extracted folder. The installer uses `~/.local` unless you select another writable folder with `--prefix`.

```sh
sh install.sh --demos mnist
```

The installer puts Caliper and its command tools in the bin folder of the prefix. It installs a private Python 3.12 runtime under share/caliper. The MNIST option installs the CUDA versions of PyTorch and TorchVision. The first installation needs network access for Python and its packages unless you supply a local uv cache. The first run needs the MNIST data set.

Start the application from your desktop session.

```sh
"$HOME/.local/bin/caliper"
```

Open **Demos**, select **MNIST**, then select **Launch**. Caliper starts the model and opens Class Separation. Use the instrument tabs to inspect Decision Boundary, Digit Occlusion, Spatial Robustness and Stroke Evidence.

If the login shell does not include the command folder in `PATH`, the installer adds a marked block to its profile. Use `--no-modify-path` to skip this step. To repeat only this step, run `sh "$HOME/.local/share/caliper/install.sh" --cli-only`. Replace `$HOME/.local` with your prefix if necessary.

If the shell cannot report its path, the installer prints the folder to add to `PATH`. It leaves the profile intact.

To upgrade, close Caliper. Extract the new archive in a separate folder. Run the same installation command from that folder with the same prefix.

An upgrade removes obsolete recorded files inside the prefix and keeps the record for files in linked folders outside it. It keeps your own files in the same folders. If the installation has no record, the first upgrade keeps the old files except for the previous Caliper wheel.

To repair the private runtime, run the installed script with `--runtime-only`. The installation record must name exactly one Caliper wheel, and that file must exist. Without a record, the wheels folder must contain exactly one Caliper wheel.

## Removal

Run `sh "$HOME/.local/share/caliper/install.sh" --uninstall` to remove the default installation. For another prefix, use its installed script. The installer removes its profile block, its private Python runtime and the files in its record. This includes package files that you edit. It keeps user data. Add `--purge` to delete the Caliper data folder and all its contents, including imported files.

If the installation has no record, install the same release again at the same prefix. Then run the removal command.
