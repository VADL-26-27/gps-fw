# GNSS to LoRa telemetry

The foreground loop continually feeds UART1 bytes to `gps_stream_feed()` and
services RAK replies with `lora_poll()`. TIM2 schedules one foreground tick per
second. No mailbox access or radio operation runs in the timer ISR.

On each consumed tick, `telemetry_tick()` prepares `logPacket` and `rfPacket`
from the latest usable fix. A checksum-valid NAV-PVT reporting an unusable fix
stops records immediately. A missing or repeatedly replayed epoch becomes stale
after `GPS_FIX_MAX_AGE_MS` (1500 ms). Without a fresh usable fix, the tick instead
attempts to transmit the exact 13-byte ASCII message `NO LOCK FOUND`. It creates
no flash record and leaves the last record/RF snapshot unchanged. This also
covers startup with no GNSS bytes and a disconnected GNSS. When fresh valid fixes
return, binary GPS transmission and eligible logging resume automatically.
Time without usable UTC is represented by `unix_time_ms == 0`.

`currFix.sequence` counts accepted GNSS epochs. `logPacket.sequence` and
`rfPacket.sequence` instead count prepared **1 Hz records** and match each other.
They restart at one after an MCU reset and wrap naturally at 32 bits.

## SPI logging

Logging is **disabled after every boot or MCU reset**. Send the exact command
`BEGIN_LOG` followed by CR, LF, or CRLF on USART2 (115200 baud, 8N1). USART2 RX
is PA3; TX is PA2. Use a connected 3.3 V UART console/VCP; the ST-Link SWD
connection alone does not deliver these UART bytes. The reply is
`LOGGING_ENABLED` when the flash logger is READY. `LOG_END` disables new enqueues
and flushes pending records. `LOG_STATUS`, `LOG_DUMP`, and `LOG_CLEAR` provide
status, extraction, and explicit erasure. Reboot preserves the log and disables
recording; occupied flash refuses another session until explicitly cleared.
See [SPI logging commands and download instructions](logging.md).

GNSS parsing, snapshots and radio transmission run before and after `BEGIN_LOG`.
Only flash record enqueues are gated. The successful `telemetry_tick()` branch
in `src/main.c` copies `logPacket` into `logger_enqueue()` once per second while
enabled. This runs even when the radio is unavailable, busy, or cannot queue a
command; it does not mean the radio has finished transmitting.
`logging_sample_count` counts accepted RAM enqueues. The logger programs groups
of four records asynchronously and verifies them through the flash driver.
`logger_stats.written_records` counts completed, verified flash records.

## Debugger watches

- `gnss`: valid/invalid/duplicate fix counts, framing/checksum errors, availability
  and the local millisecond time of the last new valid epoch.
- `gnss_uart_fault_count`, `uart1.rx_error_count`, `uart1.rx_drop_count`.
- `logging_enabled`, `logging_sample_count`, `logger_status`, `logger_stats`.
- `telemetry_stats`: processed ticks, valid GPS records, total queued GPS/status
  transmissions, and radio skip/failure reasons. `skipped_no_fix_count` and
  `skipped_stale_count` count skipped GPS records; those ticks now attempt status
  transmission. `no_lock_count` counts status ticks, and
  `no_lock_tx_queued_count` counts successfully queued status transmissions.
- `timer2_ticks`, `timer2_coalesced_tick_count`: elapsed timer interrupts and ticks
  merged because foreground processing had not yet consumed the previous flag.
  Missed ticks are counted, not replayed as a burst of transmissions.
- `rak_tx_status`, `rak_tx_confirmed_count`, `rak_error_count`,
  `rak_timeout_count`, `rak_last_response`.

## Receiver

Use `examples/lora_receiver/lora_receiver.ino` with `telemetry_decode.h` in the
same sketch folder, a Heltec WiFi LoRa 32 V4, and RadioLib 7.4.0 or newer. The
sketch was built with Heltec-esp32 3.0.3 and RadioLib 7.8.1. Open the serial
monitor at 115200. Both radios use 915 MHz, SF12, 125 kHz bandwidth, CR4/8,
eight-symbol preamble, and the private sync word.
These SF12 settings take about three seconds per 44-byte transmission, so RF
sends run slower than the 1 Hz logging schedule and busy skips are expected.
The timer requests a GPS or no-lock transmission once per second, but sends
only when the radio is configured and idle. Busy ticks are skipped instead of
building a backlog. `rak_attempt_count` and `rak_tx_confirmed_count` count both
GPS packets and no-lock status messages.

The sketch rejects radio CRC errors, validates payload length and position,
prints position, accuracy, velocity, status and sequence, and reports sequence
gaps/duplicates/backward changes. Gaps count records not received; they include
transmitter-side skipped sends, so they do not by themselves measure RF loss.
A backward sequence may mean reboot or reordering; the receiver starts a new
baseline. Sequence numbers alone cannot identify a reboot unambiguously.

The updated receiver prints `NO LOCK FOUND` and counts `noLockPackets` for the
exact text status, after radio CRC validation and before binary GPS decoding.
Status packets do not enter the GPS sequence tracker. Upload the updated
receiver sketch along with the STM32 firmware to recognize these messages.

The valid-fix RF payload is exactly **44 bytes**, with little-endian multibyte fields:

| Offset | Field | Type / units |
| --- | --- | --- |
| 0 | GNSS time of week | uint32, ms |
| 4 | Latitude | int32, degrees x 10^7 |
| 8 | Longitude | int32, degrees x 10^7 |
| 12 | Altitude MSL | int32, mm |
| 16, 20, 24 | Velocity north, east, down | int32 each, mm/s |
| 28, 32 | Horizontal, vertical accuracy | uint32 each, mm |
| 36, 37, 38, 39 | Fix type, satellites, fix flags, time-valid flags | uint8 each |
| 40 | Record sequence | uint32 |

The flash record's CRC is not included in this RF payload. Local RAK
`+EVT:TXP2P DONE` confirms TX completion; it is not a receiving-radio ACK.

For hardware verification, compare `rfPacket` with the receiver's printed
coordinates/units, verify records prepare at 1 Hz (RF sequences may have gaps),
send `BEGIN_LOG` to enable logging, disconnect GNSS to check that logging stops
and `NO LOCK FOUND` is received after the freshness timeout, then reconnect to
verify automatic GPS/logging recovery. Temporarily remove radio availability to check that
records continue preparing while RF skip counters increase. No hardware test is
performed by the host tests in `test/`.

## Log the Heltec receiver over USB

Close the Arduino serial monitor, connect the Heltec, and run these commands
from the repository root. Replace the example port with the one listed for
your receiver.

```sh
python3 -m pip install pyserial
python3 -m serial.tools.list_ports
python3 scripts/lora_log.py /dev/cu.usbserial-0001
```

The script uses 115200 baud and creates `lora_YYYYMMDD_HHMMSS.csv` in the
current directory. Use `-o data/flight.csv` to choose a new file. Existing
files are never overwritten. Press Ctrl+C to stop.

Every line appears on the console. Each complete four-line fix, including
duplicates, is flushed immediately to CSV. `received_utc` is the computer's
UTC time when it read the sequence line. `i_tow_ms` is GNSS time of week.
Startup messages, no-lock reports, errors, sequence warnings and receiver
counters appear only on the console.
