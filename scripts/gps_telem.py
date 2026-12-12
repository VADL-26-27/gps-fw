#!/usr/bin/env python3
"""Echo Heltec LoRa receiver output and save complete GPS fixes to CSV."""
import argparse
import csv
from datetime import datetime, timezone
from pathlib import Path
import re
import sys

FIELDS = [
    "received_utc", "sequence", "i_tow_ms", "rssi_dbm", "snr_db",
    "latitude_deg", "longitude_deg", "altitude_msl_m",
    "horizontal_accuracy_m", "vertical_accuracy_m", "velocity_north_m_s",
    "velocity_east_m_s", "velocity_down_m_s", "fix_type", "satellites_used",
    "fix_flags", "time_valid_flags",
]

# Capture strings in CSV order to preserve the sketch's printed precision.
NUMBER = r"(-?\d+\.\d+)"
HEADER = re.compile(
    rf"Seq=(\d+) \| GNSS tow=(\d+) ms \| RSSI={NUMBER} dBm \| SNR={NUMBER} dB"
)
DETAILS = [
    re.compile(rf"Lat={NUMBER} Lon={NUMBER} Altitude MSL={NUMBER} m"),
    re.compile(rf"Accuracy H/V={NUMBER}/{NUMBER} m \| "
               rf"Velocity N/E/D={NUMBER}/{NUMBER}/{NUMBER} m/s"),
    re.compile(r"Fix=(\d+) Satellites=(\d+) Flags=(0x[0-9A-F]{2}) "
               r"TimeFlags=(0x[0-9A-F]{2})"),
]


def monitor(port, output):
    writer = csv.writer(output)
    writer.writerow(FIELDS)
    output.flush()
    row = None
    for raw in port:
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        print(line, flush=True)
        header = HEADER.fullmatch(line)
        if header:
            received = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
            row = [received, *header.groups()]
            step = 0
        elif row is not None:
            match = DETAILS[step].fullmatch(line)
            if not match:
                # Discard interrupted fixes until the next sequence header.
                row = None
                continue
            row.extend(match.groups())
            step += 1
            if step == len(DETAILS):
                writer.writerow(row)
                output.flush()
                row = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Receiver serial port, e.g. /dev/cu.usbserial-0001 or COM3")
    parser.add_argument("-o", "--output", type=Path, help="New CSV file (default: timestamped)")
    parser.add_argument("--baud", type=int, default=115200)
    args = parser.parse_args()
    path = args.output or Path(datetime.now().strftime("lora_%Y%m%d_%H%M%S.csv"))
    try:
        import serial
    except ImportError:
        parser.exit(1, "Install pyserial with python3 -m pip install pyserial\n")

    try:
        with serial.Serial(args.port, args.baud) as port, \
                path.open("x", newline="", encoding="utf-8") as output:
            print(f"Logging to {path}. Press Ctrl+C to stop.", file=sys.stderr)
            monitor(port, output)
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{parser.prog}: {exc}\n")


if __name__ == "__main__":
    main()
