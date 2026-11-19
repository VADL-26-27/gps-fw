"""Cross-check the actual C logger dump with Python/zlib and the CSV decoder."""
import contextlib
import importlib.util
import io
from pathlib import Path
import struct
import sys
import tempfile
import types
import zlib

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location("gps_log", "scripts/gps_log.py")
gps_log = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gps_log)

raw = Path("build/test_gps_dump.bin").read_bytes()
target = io.StringIO()
with contextlib.redirect_stderr(io.StringIO()):
    records, warnings, complete = gps_log.decode(raw, target)
assert records == 9 and warnings == 1 and complete  # One deliberate queue overflow.
rows = target.getvalue().splitlines()
assert len(rows) == 10
assert "36.1434131,-86.8053556,185.713,0.148,-0.069,-0.17" in rows[1]
assert rows[1].split(",")[-2] == "1"
assert rows[-1].split(",")[-2] == "9"
for offset in range(0, 5 * 256, 256):
    page = raw[offset:offset + 256]
    assert zlib.crc32(page[:252]) == struct.unpack_from("<I", page, 252)[0]

damaged = bytearray(raw)
damaged[256 + 40] ^= 0x80
with contextlib.redirect_stderr(io.StringIO()):
    records, warnings, complete = gps_log.decode(damaged, io.StringIO())
assert records == 5 and warnings >= 2 and complete
with contextlib.redirect_stderr(io.StringIO()):
    records, warnings, complete = gps_log.decode(raw[:4 * 256], io.StringIO())
assert records == 9 and warnings >= 1 and not complete

# A valid page CRC must not conceal an invalid per-record CRC.
damaged = bytearray(raw)
damaged[256 + 40] ^= 0x80
struct.pack_into("<I", damaged, 256 + 252, zlib.crc32(damaged[256:256 + 252]))
with contextlib.redirect_stderr(io.StringIO()):
    records, warnings, complete = gps_log.decode(damaged, io.StringIO())
assert records == 8 and warnings >= 2 and complete

verified = io.StringIO()
assert gps_log.parse_dump(io.BytesIO(raw), verified) == (9, 1)
assert verified.getvalue() == target.getvalue()


def strict_failure(data, message, prefix_records):
    target = io.StringIO()
    try:
        gps_log.parse_dump(io.BytesIO(data), target)
        raise AssertionError("Malformed log accepted as a complete session")
    except ValueError as exc:
        assert message in str(exc), str(exc)
    assert len(target.getvalue().splitlines()) - 1 == prefix_records


def edit_word(page_index, offset, value):
    damaged = bytearray(raw)
    start = page_index * 256
    struct.pack_into("<I", damaged, start + offset, value)
    struct.pack_into("<I", damaged, start + 252,
                     zlib.crc32(damaged[start:start + 252]))
    return damaged


strict_failure(b"", "no valid completion footer", 0)
strict_failure(raw[:4 * 256], "no valid completion footer", 9)
strict_failure(raw[:4 * 256 + 7], "truncated page", 9)
strict_failure(raw[256:], "header/version/sequence", 0)
strict_failure(edit_word(2, 12, 99), "header/version/sequence", 4)
strict_failure(edit_word(0, 8, 2), "header/version/sequence", 0)
strict_failure(edit_word(2, 4, 1), "unexpected page type", 4)
strict_failure(edit_word(2, 16, 0), "invalid record count", 4)
strict_failure(edit_word(2, 16, 5), "invalid record count", 4)
strict_failure(edit_word(4, 20, 10), "record/drop totals", 9)
strict_failure(edit_word(4, 24, 0), "record/drop totals", 9)
damaged = bytearray(raw)
damaged[2 * 256 + 40] ^= 1
strict_failure(damaged, "page CRC mismatch", 4)
struct.pack_into("<I", damaged, 2 * 256 + 252, zlib.crc32(damaged[512:764]))
strict_failure(damaged, "record CRC mismatch", 4)
strict_failure(raw + b"OTHER LOG", "unexpected data after completion footer", 9)

class FakeSerial:
    stream = b""
    writes = 0

    def __init__(self, **kwargs):
        self.data = bytearray(self.stream)
    def __enter__(self):
        return self
    def __exit__(self, *args):
        pass
    def open(self):
        pass
    def reset_input_buffer(self):
        pass
    def write(self, data):
        assert data == b"LOG_DUMP\n"
        FakeSerial.writes += 1
    def read(self, length):
        part = self.data[:min(length, 7)]  # Deliberately fragmented serial reads.
        del self.data[:len(part)]
        return part

sys.modules["serial"] = types.SimpleNamespace(Serial=FakeSerial)
with tempfile.TemporaryDirectory(dir="build") as directory:
    destination = Path(directory) / "log.bin"
    FakeSerial.stream = gps_log.BANNER + b"D" + raw + b"E"
    with contextlib.redirect_stderr(io.StringIO()):
        gps_log.download("COM_TEST", destination)
    assert destination.read_bytes() == raw
    try:
        gps_log.download("COM_TEST", destination)
        raise AssertionError("Existing dump overwritten")
    except FileExistsError:
        pass
    assert FakeSerial.writes == 1
    # Support the same positional command style as the supplied flight tool.
    cli_bin = Path(directory) / "cli.bin"
    cli_csv = Path(directory) / "cli.csv"
    with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
        gps_log.main(["download", "COM_TEST", str(cli_bin)])
        gps_log.main(["parse", str(cli_bin), str(cli_csv)])
    assert cli_bin.read_bytes() == raw
    assert cli_csv.read_text() == verified.getvalue().replace("\r\n", "\n")
    interrupted = Path(directory) / "interrupted.bin"
    interrupted.write_bytes(raw[:4 * 256])
    prefix = Path(directory) / "prefix.csv"
    with contextlib.redirect_stderr(io.StringIO()):
        try:
            gps_log.main(["parse", str(interrupted), str(prefix)])
            raise AssertionError("Interrupted strict parse returned success")
        except SystemExit as exc:
            assert exc.code == 1
    assert len(prefix.read_text().splitlines()) == 10
    recovered = Path(directory) / "recovered.csv"
    with contextlib.redirect_stderr(io.StringIO()):
        gps_log.main(["parse", str(interrupted), str(recovered), "--recover"])
    assert len(recovered.read_text().splitlines()) == 10
    for index, stream in enumerate((b"LOG_DUMP REFUSED\r\n",
                                    gps_log.BANNER + b"D" + raw + b"X",
                                    gps_log.BANNER + b"D" + raw[:100])):
        FakeSerial.stream = stream
        partial = Path(directory) / f"partial-{index}.bin"
        try:
            gps_log.download("COM_TEST", partial)
            raise AssertionError("Failed transfer accepted")
        except RuntimeError:
            pass
        assert partial.exists()
        if index == 1:
            assert partial.read_bytes() == raw
print("GPS dump decoder tests passed: C wire format, signed fields, page/record "
      "CRC-32, CSV values, corrupt page recovery, interrupted session, serial "
      "download framing/timeouts, partial preservation, overwrite refusal, "
      "strict header/sequence/footer validation, download/parse CLI.")
