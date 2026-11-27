#!/usr/bin/env bash
set -euo pipefail

# Codespaces/devcontainer bootstrap for the Butterscotch Xbox 360 (xSDK) port.
# Installs host packages needed to build the powerpc-xsdk-elf toolchain, xSDK, and
# the project's host checks. The toolchain/xSDK build itself is intentionally NOT run
# automatically because it is long and resource-intensive.

sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential gcc g++ make cmake ninja-build pkg-config \
  bison flex texinfo gawk \
  libgmp-dev libmpfr-dev libmpc-dev \
  curl ca-certificates git patch xz-utils python3 \
  clang file rsync

echo
echo "Devcontainer ready. Next steps (see docs/BUILDING.md §Codespaces):"
echo "  1. git clone https://github.com/xenosworks/xsdk \"\${XSDK_ROOT:-$HOME/xsdk}\""
echo "  2. git -C \"\${XSDK_ROOT:-$HOME/xsdk}\" checkout 9e6de98f6b5d737bce0fecd2864edae94bdd2637"
echo "  3. PREFIX=\"\${XSDK_PREFIX:-$HOME/xsdk-gcc}\" WORK=\"\${XSDK_WORK:-$HOME/xsdk-gcc-work}\" JOBS=\$(nproc) bash \"\${XSDK_ROOT:-$HOME/xsdk}/tools/toolchain/build.sh\""
echo "  4. make -C \"\${XSDK_ROOT:-$HOME/xsdk}\" -j\$(nproc) build/libxsdk.a build/host/libxsc.so"
echo "  5. Configure/build probe or engine with -DCMAKE_TOOLCHAIN_FILE=\"\${XSDK_ROOT:-$HOME/xsdk}/cmake/xsdk.cmake\""
