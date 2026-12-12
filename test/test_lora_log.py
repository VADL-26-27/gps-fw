"""Run with python3 -m unittest discover -s test -p test_lora_log.py from the repository root."""
import contextlib
import csv
import io
import unittest

from scripts.lora_log import monitor

FIX = (
    "Seq=42 | GNSS tow=12345 ms | RSSI=-110.5 dBm | SNR=-7.0 dB\n"
    "Lat=36.1434131 Lon=-86.8053556 Altitude MSL=185.713 m\n"
    "Accuracy H/V=1.200/2.300 m | Velocity N/E/D=0.148/-0.069/-0.170 m/s\n"
    "Fix=3 Satellites=10 Flags=0xAF TimeFlags=0x07\n"
)


class ReceiverTest(unittest.TestCase):
    def capture(self, text):
        console = io.StringIO()
        output = io.StringIO()
        with contextlib.redirect_stdout(console):
            monitor(io.BytesIO(text.encode()), output)
        self.assertEqual(console.getvalue(), text.replace("\r\n", "\n"))
        return list(csv.DictReader(io.StringIO(output.getvalue())))

    def test_fix_and_duplicate(self):
        rows = self.capture(FIX + "Good=1 Unreceived=0 Duplicates=0 CRC errors=0\r\n"
                            + FIX + "Duplicate record sequence.\r\n")
        self.assertEqual(len(rows), 2)
        for row in rows:
            self.assertTrue(row["received_utc"].endswith("+00:00"))
            self.assertEqual(row["sequence"], "42")
            self.assertEqual(row["snr_db"], "-7.0")
            self.assertEqual(row["longitude_deg"], "-86.8053556")
            self.assertEqual(row["velocity_down_m_s"], "-0.170")
            self.assertEqual(row["time_valid_flags"], "0x07")

    def test_interrupted_and_malformed_fixes(self):
        header, rest = FIX.split("\n", 1)
        rows = self.capture("LoRa receiver ready\r\n" + header + "\n"
                            "NO LOCK FOUND | RSSI=-85.0 dBm | SNR=1.0 dB | Status packets=1\n"
                            + rest + FIX.replace("36.1434131", "bad")
                            + header + "\n" + FIX.replace("Seq=42", "Seq=43")
                            + header + "\n")
        self.assertEqual([row["sequence"] for row in rows], ["43"])
