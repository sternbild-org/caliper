# Caliper Desktop for Linux

The Linux aarch64 package targets the NVIDIA GB10. Use an Xorg session on the desktop. The NVIDIA driver must support CUDA 13.2 and Vulkan. The Vulkan device must support host memory import and presentation to the Xorg display.

Extract the archive. Open a terminal in the extracted folder. Use a writable installation prefix. The command below uses the standard local prefix for your account.

```sh
sh install.sh --prefix "$HOME/.local" --demos mnist
```

The installer puts Caliper and its command tools in the bin folder of the prefix. It installs a private Python 3.12 runtime under share/caliper. The MNIST option installs the CUDA versions of PyTorch and TorchVision. The first installation needs network access for Python and its packages unless you supply a local uv cache. The first run needs the MNIST data set.

Start the application from your desktop session.

```sh
"$HOME/.local/bin/caliper"
```

Open **Demos**, select **MNIST**, then select **Launch**. Caliper starts the model and opens Class Separation. Use the instrument tabs to inspect Decision Boundary, Digit Occlusion, Spatial Robustness and Stroke Evidence.

## Package Upgrades

Close Caliper and extract the new archive in a separate folder. Run the same installation command from that folder with the same prefix.

The installer records package files in `share/caliper/.install-files` under the prefix. An upgrade removes recorded files that the new release omits. It keeps your other files in the same folders and leaves files outside the prefix in place. If the copy stops, the record covers both releases.

An older installation without a record cannot identify its package files. The first upgrade keeps those files except for earlier Caliper wheels. After that upgrade, runtime repair uses only the wheel in the record.
