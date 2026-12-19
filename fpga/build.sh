#!/bin/bash
# Build the scope design: simulate, synthesise, place and route, pack.
# Output: out/scope.fs, in the exact shape of the stock image (115,638 bytes).
# The three simulations (several minutes) run beside the build and gate it: a
# failing test leaves no bitstream.
set -euo pipefail
cd "$(dirname "$0")"; F=$PWD; T=$F/.toolchain; B=$T/oss-cad-suite/bin
PY=$T/venv/bin/python; NP=$T/nextpnr/build/nextpnr-himbaechel
STOCK=out/stock.fs
[ -x "$NP" ] && [ -x "$B/yosys" ] || { echo "run ./setup.sh first"; exit 1; }
export PYTHONHASHSEED=0      # same inputs, same bitstream
mkdir -p out; rm -f out/scope.fs out/packed.fs
trap 'kill $(jobs -p) 2>/dev/null || true' EXIT

# Apicula wants one line per frame; this also proves our model of the file
# format, by re-emitting stock byte for byte.
"$PY" tools/stockshape.py --selftest ../fpga_bitstream/scope_bitstream_2c53t_v120.fs
"$PY" tools/stockshape.py ../fpga_bitstream/scope_bitstream_2c53t_v120.fs $STOCK

sim() {   # name, vvp argument, iverilog arguments
    local n=$1 a=$2; shift 2
    "$B/iverilog" -g2012 -DSIM_BEHAV "$@" -o "out/$n.vvp" tb/tb_cap3_top.v tb/sim_rpll.v rtl/cap3_top.v \
        && "$B/vvp" -n "out/$n.vvp" $a > "out/$n.log" && grep -q '^PASS' "out/$n.log"
}
sim tb +nofast & T1=$!
sim tb_hold "+holdonly +nofast" -Ptb.HOLD=4950000 & T2=$!      # the real 198 ms hold
sim tb_fast +fastonly & T3=$!

# -noalu: the carry-chain build simulates correctly but answers SPI with a
# constant on the real chip. Cause unknown; see README.md, "Open questions".
# -nowidelut: without it the mapper spends hundreds of LUTs feeding wide muxes:
# 1824 LUTs against 1099 when measured on 2026-12-18, and slower.
"$B/yosys" -q -p "read_verilog rtl/cap3_top.v; synth_gowin -top cap3_top -noalu -nowidelut -json out/synth.json"
NEXTPNR_GOWIN_NO_SEGMENTS=1 NEXTPNR_GOWIN_PLL_SPINES="TRPLL0CLK1:SPINE18,SPINE26;TRPLL0CLK2:SPINE21,SPINE29" \
"$NP" --device GW1N-UV1P5QN48XFC7/I6 --vopt family=GW1N-2 --vopt sspi_as_gpio --vopt cst=cap3.cst --sdc clocks.sdc --seed 3 --timing-allow-fail --detailed-timing-report \
    --json out/synth.json --write out/pnr.json --report out/report.json > out/pnr.log 2>&1 || { tail -20 out/pnr.log; exit 1; }
"$PY" tools/check_timing.py out/pnr.json out/report.json
"$PY" tools/stock_pll.py inject "$STOCK" out/pnr.json
GOWIN_PACK_STOCK_TIES=$STOCK GOWIN_PACK_STOCK_CFG=1 "$PY" -m apycula.gowin_pack -d GW1N-2 \
    --sspi_as_gpio --mspi_as_gpio --allow_pinless_io -o out/packed.fs out/pnr.json > out/pack.log 2>&1 || { tail -20 out/pack.log; exit 1; }
"$PY" tools/stock_pll.py verify "$STOCK" out/packed.fs
wait $T1 || { echo "simulation failed"; tail -20 out/tb.log; exit 1; }
wait $T2 || { echo "hold simulation failed"; tail -20 out/tb_hold.log; exit 1; }
wait $T3 || { echo "speed simulation failed"; tail -20 out/tb_fast.log; exit 1; }
"$PY" tools/stockshape.py out/packed.fs out/scope.fs
echo "simulations passed; built out/scope.fs"
sha256sum out/scope.fs
