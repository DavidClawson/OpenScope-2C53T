"""Exercise the actual firmware reader and corruption guards with a host compiler."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from pack_fpga import generate, pack, read_header

FW = Path(__file__).resolve().parents[1] / "firmware"
DRV = FW / "src/drivers"


class Packing(unittest.TestCase):
    def test_wire(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            header = DRV / "fpga_bitstream_own.h"
            _, wire = read_header(header)
            generate(header, d / "packed_fpga.h")
            (d / "payload").write_bytes(pack(wire))
            exe = d / "reader"
            subprocess.run([os.environ.get("CC_FOR_BUILD", "cc"), "-std=c11",
                            "-Wall", "-Wextra", "-Werror", "-DFPGA_PAYLOAD_LZ4",
                            "-I", DRV, "-I", d, DRV / "fpga_payload.c",
                            FW / "tests/test_fpga_blocks.c", "-o", exe], check=True)
            subprocess.run([exe, d / "payload", "1", d / "wire"], check=True)
            self.assertEqual((d / "wire").read_bytes(), wire)


if __name__ == "__main__":
    unittest.main()
