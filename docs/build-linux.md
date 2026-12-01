# Linux AppImage

From a clone of Magic-Sand-Unlimited, create an output directory and run Docker Compose with BuildKit:

```sh
mkdir -p ../executables
BUILD_UID="$(id -u)" BUILD_GID="$(id -g)" docker compose run --build --rm build
```

The service compiles the C++ engine with openFrameworks 0.9.3 and writes `../executables/Magic-Sand-x86_64.AppImage`. Set `MAGIC_SAND_BUILD_OUTPUT` to an existing directory to choose another destination. Set `MAGIC_SAND_BUILD_JOBS=1` if the compiler runs out of memory.

Run on a Linux x86-64 desktop with X11 or XWayland, host OpenGL libraries, and `libusb-1.0`. Docker is only needed to build the package.

```sh
../executables/Magic-Sand-x86_64.AppImage
APPIMAGE_EXTRACT_AND_RUN=1 ../executables/Magic-Sand-x86_64.AppImage
```

The second command works on hosts where FUSE is unavailable. Connect the projector as an extended display before starting the engine.

## Kinect v1 on Linux

Magic Sand checks the Kinect at launch and requests administrator authorization if a connected camera needs preparation. Run with `--no-kinect-setup` to skip this step. When no camera is connected, the application opens directly.

You can also check the camera or run the preparation separately:

```sh
../executables/Magic-Sand-x86_64.AppImage --check-kinect
sudo env APPIMAGE_EXTRACT_AND_RUN=1 ../executables/Magic-Sand-x86_64.AppImage --setup-kinect
../executables/Magic-Sand-x86_64.AppImage --check-kinect
```

### Why administrator authorization is requested

Only the Kinect setup helper needs elevated privileges. The game itself runs as the desktop user. The helper changes three host settings:

| Setting | Purpose |
| --- | --- |
| `/etc/udev/rules.d/60-magic-sand-kinect.rules` | Gives the active desktop user access to Kinect v1 USB devices and keeps their USB interfaces awake while capturing. |
| `/etc/modprobe.d/magic-sand-kinect.conf` | Prevents the Linux webcam driver `gspca_kinect` from claiming the camera again. The helper releases the currently bound Kinect camera interfaces so libfreenect can open the depth stream. |
| `/sys/module/usbcore/parameters/usbfs_memory_mb` and `/etc/tmpfiles.d/magic-sand-kinect.conf` | Raise and persist the USB transfer buffer to at least 64 MB. An existing larger or unlimited buffer is preserved. |

Docker Compose packages the helper. Setup runs on the Linux host with the camera connected and requires udev. If you decline authorization, Magic Sand still opens. Use `--no-kinect-setup` to omit the launch-time check and preparation, or `--check-kinect` to diagnose the camera without making changes. Reconnect the Kinect if the diagnosis still reports a USB permissions problem after setup.

## Calibration data

The AppImage reuses a `Magic-Sand-Data` folder next to it if present. Otherwise it stores data under `${XDG_DATA_HOME:-$HOME/.local/share}/magic-sand`. Set `MAGIC_SAND_DATA` to select a separate calibration directory.
