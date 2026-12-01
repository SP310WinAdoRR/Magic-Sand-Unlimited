ARG MAGIC_SAND_TOOLCHAIN=toolchain
FROM ubuntu:16.04@sha256:1f1a2d56de1d604801a9671f301190704c25d604a416f59e03c04f5c6ffee0d6 AS toolchain

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y \
    wget \
    curl \
    git \
    build-essential \
    pkg-config \
    file \
    fuse \
    libfuse2 \
    zlib1g-dev \
    libusb-1.0-0-dev \
    imagemagick \
    desktop-file-utils \
    ca-certificates \
    sudo \
    software-properties-common \
    && rm -rf /var/lib/apt/lists/*

# 1. Download and compile openFrameworks v0.9.3 core
WORKDIR /opt
RUN wget -q https://openframeworks.cc/versions/v0.9.3/of_v0.9.3_linux64_release.tar.gz && \
    tar -xzf of_v0.9.3_linux64_release.tar.gz && \
    mv of_v0.9.3_linux64_release of && \
    rm of_v0.9.3_linux64_release.tar.gz

# Install the openFrameworks 0.9.3 development dependencies together on Xenial.
RUN apt-get update && apt-get install -y --no-install-recommends \
    libjack-jackd2-dev freeglut3-dev libasound2-dev libxmu-dev libxxf86vm-dev \
    libgl1-mesa-dev libglu1-mesa-dev libraw1394-dev libudev-dev libdrm-dev \
    libglew-dev libopenal-dev libsndfile-dev libfreeimage-dev libcairo2-dev \
    libfreetype6-dev libssl-dev libpulse-dev libgtk-3-dev libopencv-dev \
    libassimp-dev librtaudio-dev libboost-filesystem-dev libgstreamer1.0-dev \
    libgstreamer-plugins-base1.0-dev libxi-dev libxrandr-dev \
    && rm -rf /var/lib/apt/lists/*

# Rebuild the static Poco libraries for GCC 5's C++ ABI.
ARG MAGIC_SAND_BUILD_JOBS=2
WORKDIR /opt/of/scripts/apothecary
RUN ./apothecary -j${MAGIC_SAND_BUILD_JOBS} update poco && \
    test -s /opt/of/libs/poco/lib/linux64/libPocoFoundation.a && rm -rf build/poco

ENV PROJECT_OPTIMIZATION_CFLAGS_RELEASE="-O3 -DNDEBUG -march=x86-64 -mtune=generic"
WORKDIR /opt/of/libs/openFrameworksCompiled/project
RUN make Release -j"${MAGIC_SAND_BUILD_JOBS}"

# 2. Patch ofxKinect for Kinect for Windows v1 (Model 1473 / K4W: camera-only stream)
RUN sed -i 's/FREENECT_DEVICE_MOTOR | FREENECT_DEVICE_CAMERA/FREENECT_DEVICE_CAMERA/g' \
    /opt/of/addons/ofxKinect/src/ofxKinect.cpp

# 3. Clone community addons pinned to exact verified commit SHAs
WORKDIR /opt/of/addons
RUN git clone https://github.com/kylemcdonald/ofxCv.git && \
    git -C ofxCv checkout f6181bc1e043ffd647410fc90166d6fe48dd97b4 && \
    git clone https://github.com/braitsch/ofxParagraph.git && \
    git -C ofxParagraph checkout 41dbfd2e07e00e358629d470dd1b6f986dee2b70 && \
    git clone https://github.com/thomwolf/ofxDatGui.git && \
    git -C ofxDatGui checkout 0c2230afa68fe5dea822932f6b4c178778af9440 && \
    git clone https://github.com/braitsch/ofxModal.git && \
    git -C ofxModal checkout 71bfaa283407bbe58b921fd581d8665f21cf5eb8

# 4. Install AppImage packaging tools
WORKDIR /opt/appimage
RUN wget -q https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20240109-1/linuxdeploy-x86_64.AppImage && \
    wget -q https://github.com/AppImage/AppImageKit/releases/download/continuous/appimagetool-x86_64.AppImage && \
    echo 'c86d6540f1df31061f02f539a2d3445f8d7f85cc3994eee1e74cd1ac97b76df0  linuxdeploy-x86_64.AppImage' | sha256sum -c - && \
    echo 'b90f4a8b18967545fda78a445b27680a1642f1ef9488ced28b65398f2be7add2  appimagetool-x86_64.AppImage' | sha256sum -c - && \
    chmod +x linuxdeploy-x86_64.AppImage appimagetool-x86_64.AppImage

FROM ${MAGIC_SAND_TOOLCHAIN} AS package
ENV OF_ROOT=/opt/of
ENV PROJECT_OPTIMIZATION_CFLAGS_RELEASE="-O3 -DNDEBUG -march=x86-64 -mtune=generic"
ARG MAGIC_SAND_BUILD_JOBS=2
WORKDIR /build
COPY Makefile config.make addons.make icon.ico ./
COPY src ./src
COPY bin/data ./bin/data
RUN make APPNAME=Magic-Sand -j"${MAGIC_SAND_BUILD_JOBS}"
COPY packaging ./packaging
RUN sh packaging/package-appimage.sh

FROM ubuntu:16.04@sha256:1f1a2d56de1d604801a9671f301190704c25d604a416f59e03c04f5c6ffee0d6 AS build
COPY --from=package /release/ /release/
