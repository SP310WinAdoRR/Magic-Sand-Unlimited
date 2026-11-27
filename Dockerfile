# ==============================================================================
# Application Builder & USB Portable Packager for Magic-Sand-Expanded
# Usage:
#   docker compose up --build
# Outputs self-contained USB-ready bundle into ./dist/Magic-Sand-USB/
# ==============================================================================
ARG TOOLCHAIN_IMAGE=magic-sand-appimage-builder:latest
FROM ${TOOLCHAIN_IMAGE}

ENV DEBIAN_FRONTEND=noninteractive
ENV OF_ROOT=/opt/of
ENV APPIMAGE_EXTRACT_AND_RUN=1

COPY scripts/package_inside_docker.sh /usr/local/bin/package_inside_docker.sh
RUN chmod +x /usr/local/bin/package_inside_docker.sh

WORKDIR /tmp/build
ENTRYPOINT ["/usr/local/bin/package_inside_docker.sh"]
