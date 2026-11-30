# ==============================================================================
# Application Builder & USB Portable Packager for Magic-Sand-Expanded
# Usage:
#   Invoked by Docker Compose with a local build entry point.
# Outputs self-contained USB-ready bundle into ./dist/Magic-Sand-USB/
# ==============================================================================
ARG TOOLCHAIN_IMAGE=magic-sand-appimage-builder:latest
FROM ${TOOLCHAIN_IMAGE}

ENV DEBIAN_FRONTEND=noninteractive
ENV OF_ROOT=/opt/of
ENV APPIMAGE_EXTRACT_AND_RUN=1

WORKDIR /tmp/build
