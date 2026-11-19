"""Copy a GPS log CSV, omitting rows that report zero satellites."""

import argparse
import csv
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    try:
        with args.input.open(encoding="utf-8-sig", newline="") as source:
            reader = csv.reader(source, strict=True)
            header = next(reader, [])
            if header.count("satellites_used") != 1:
                raise ValueError("Expected exactly one satellites_used column")
            satellite_column = header.index("satellites_used")

            kept = []
            removed = 0
            for row in reader:
                if len(row) != len(header):
                    raise ValueError(f"Wrong number of columns on line {reader.line_num}")
                try:
                    satellites = int(row[satellite_column])
                except ValueError:
                    raise ValueError(
                        f"Invalid satellites_used on line {reader.line_num}"
                    ) from None
                if satellites == 0:
                    removed += 1
                else:
                    kept.append(row)

        # Exclusive creation protects the original and any existing output.
        with args.output.open("x", encoding="utf-8", newline="") as target:
            writer = csv.writer(target)
            writer.writerow(header)
            writer.writerows(kept)
    except (OSError, ValueError, csv.Error) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")

    print(f"Kept {len(kept)} rows and removed {removed}. Wrote {args.output}")


if __name__ == "__main__":
    main()
