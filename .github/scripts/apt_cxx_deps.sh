#!/usr/bin/env bash
# System packages for the Linux C++ jobs (Ubuntu 24.04): GCC 14, Ninja, Qt 6 incl.
# Charts from apt (docs/plan.md 1.2), and the autotools/pkg-config that vcpkg ports
# of the GDAL/PROJ stack need when they build from source.
set -euo pipefail
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  gcc-14 g++-14 ninja-build pkg-config \
  autoconf autoconf-archive automake libtool bison flex \
  qt6-base-dev qt6-base-dev-tools qt6-charts-dev \
  libgl1-mesa-dev libxkbcommon-dev
