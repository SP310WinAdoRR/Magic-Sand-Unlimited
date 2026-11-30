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

The second command works on hosts where FUSE is unavailable. For Kinect access, use your distribution's libfreenect udev rules and ensure the camera interface is available to libfreenect. If a webcam driver claims the camera interface, release it before launching Magic Sand. Connect the projector as an extended display before starting the engine.

The AppImage reuses a `Magic-Sand-Data` folder next to it if present. Otherwise it stores data under `${XDG_DATA_HOME:-$HOME/.local/share}/magic-sand`. Set `MAGIC_SAND_DATA` to select a separate calibration directory.
