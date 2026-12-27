#!/usr/bin/env bash
# Intel ifx on Ubuntu CI runners, following oneapi-src/oneapi-ci
# (scripts/setup_apt_repo_linux.sh, install_linux_apt.sh, cache_exclude_linux.sh;
# SPDX-FileCopyrightText: 2020-2022 Intel Corporation, SPDX-License-Identifier: MIT).
#
#   ifx_linux.sh setup-repo          add Intel's oneAPI apt repository
#   ifx_linux.sh install <package>   install a pinned package, e.g. intel-oneapi-compiler-fortran-2025.3
#   ifx_linux.sh trim <version>      drop unused parts of /opt/intel/oneapi/compiler/<version> before caching
set -euo pipefail

case "${1:-}" in
  setup-repo)
    wget -qO- https://apt.repos.intel.com/intel-gpg-keys/GPG-PUB-KEY-INTEL-SW-PRODUCTS.PUB \
      | gpg --dearmor | sudo tee /usr/share/keyrings/oneapi-archive-keyring.gpg > /dev/null
    echo "deb [signed-by=/usr/share/keyrings/oneapi-archive-keyring.gpg] https://apt.repos.intel.com/oneapi all main" \
      | sudo tee /etc/apt/sources.list.d/oneAPI.list
    sudo apt-get update -o Dir::Etc::sourcelist="sources.list.d/oneAPI.list" -o APT::Get::List-Cleanup="0"
    ;;
  install)
    sudo apt-get install -y "${2:?package}"
    ;;
  trim)
    root="/opt/intel/oneapi/compiler/${2:?version}"
    for sub in linux/compiler/lib/ia32_lin linux/bin/ia32 linux/lib/emu linux/lib/oclfpga; do
      sudo rm -rf "${root:?}/$sub"
    done
    # actions/cache runs tar as the runner user.
    sudo chown -R "$(id -u):$(id -g)" /opt/intel/oneapi/compiler
    ;;
  *)
    echo "usage: $0 setup-repo | install <package> | trim <version>" >&2
    exit 2
    ;;
esac
