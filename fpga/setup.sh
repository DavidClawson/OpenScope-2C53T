#!/bin/bash
# Fetch and build the FPGA toolchain into fpga/.toolchain (about 3 GB, once).
# No vendor software and no licence needed.
#   Ubuntu packages: git curl build-essential cmake python3-dev python3-venv
#                    libboost-all-dev libeigen3-dev
# Everything is pinned: the same inputs give the same bitstream.
set -euo pipefail
cd "$(dirname "$0")"; F=$PWD; T=$F/.toolchain; mkdir -p "$T"
APICULA_REV=949981faeb2ccd689f01e15f1b3ee63b1a78fd12
NEXTPNR_REV=32324500c4ae33670df429d2e8e2a83b51b062ab
OSS_DATE=2026-06-13
JOBS=${JOBS:-$(nproc)}
# The chip database generator iterates over Python sets. With a random hash seed
# every install ordered it differently and gave a different (valid) layout.
export PYTHONHASHSEED=0

fetch() {   # url rev dir patch
    local sum; sum=$(sha256sum < "patches/$4")      # a changed patch means a fresh copy
    if [ "$(cat "$T/$3/.patched" 2>/dev/null)" != "$sum" ]; then
        rm -rf "${T:?}/$3"
        git clone -q --filter=blob:none "$1" "$T/$3"
        git -C "$T/$3" checkout -q "$2"
        git -C "$T/$3" apply "$F/patches/$4"
        echo "$sum" > "$T/$3/.patched"
    fi
}
# Yosys, Icarus Verilog. Set OSS_CAD_SUITE to use a copy you already have.
oss() {
    if [ -n "${OSS_CAD_SUITE:-}" ]; then ln -sfn "$OSS_CAD_SUITE" "$T/oss-cad-suite"
    elif [ ! -x "$T/oss-cad-suite/bin/yosys" ]; then
        curl -fsSL "https://github.com/YosysHQ/oss-cad-suite-build/releases/download/$OSS_DATE/oss-cad-suite-linux-x64-${OSS_DATE//-/}.tgz" | tar -xzf - -C "$T"
    fi
}
oss & OSS=$!
fetch https://github.com/YosysHQ/apicula.git "$APICULA_REV" apicula apicula-gw1n2.patch
cp chipdb/GW1N-2.msgpack.xz "$T/apicula/apycula/"
[ -x "$T/venv/bin/python" ] || python3 -m venv "$T/venv"
SETUPTOOLS_SCM_PRETEND_VERSION=0.32.0 "$T/venv/bin/pip" install -q -e "$T/apicula"
fetch https://github.com/YosysHQ/nextpnr.git "$NEXTPNR_REV" nextpnr nextpnr-gw1n2.patch
cmake -S "$T/nextpnr" -B "$T/nextpnr/build" -DARCH=himbaechel -DHIMBAECHEL_UARCH=gowin \
    -DHIMBAECHEL_GOWIN_DEVICES=GW1N-2 -DAPYCULA_INSTALL_PREFIX="$T/venv" > "$T/cmake.log" 2>&1 || { tail -30 "$T/cmake.log"; exit 1; }
cmake --build "$T/nextpnr/build" -j"$JOBS" > "$T/nextpnr-build.log" 2>&1 || { tail -30 "$T/nextpnr-build.log"; exit 1; }
wait $OSS
echo "toolchain ready in $T"
