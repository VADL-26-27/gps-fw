#include "telemetry.h"
#include "hardware.h"
#include "serial_telemetry.h"
#include <stddef.h>

volatile telemetry_stats_t telemetry_stats;
/* Numbers the records that are logged and transmitted (first record is 1). */
static uint32_t record_sequence;
/* latest->sequence (GNSS epoch count) most recently acted on. */
static uint32_t handled_epoch;
/* now when the no-lock path last ran; paces it to NO_LOCK_INTERVAL_MS. */
static uint32_t last_no_lock_ms;

bool telemetry_tick(const gps_stream_t *stream, const gps_mailbox_t *latest,
                    uint32_t now, gps_mailbox_t *record, gps_transmit_t *rf) {
  if (stream == NULL || latest == NULL || record == NULL || rf == NULL) {
    return false;
  }

  /* Act once per new GNSS epoch. The epoch is consumed whatever the outcome,
   * so an epoch discarded by a UART fault is reported once, not retried.
   * Between epochs, act only when the fix is no longer fresh, at most once
   * per NO_LOCK_INTERVAL_MS, to report no-lock.
   */
  if (latest->sequence != handled_epoch) {
    handled_epoch = latest->sequence;
  } else if (gps_stream_fix_fresh(stream, now) ||
             (uint32_t)(now - last_no_lock_ms) < NO_LOCK_INTERVAL_MS) {
    return false;
  }

  ++telemetry_stats.tick_count;
  bool have_fresh_fix = false;
  if (!stream->have_fix || !stream->fix_available) {
    ++telemetry_stats.skipped_no_fix_count;
  } else if (!gps_stream_fix_fresh(stream, now)) {
    ++telemetry_stats.skipped_stale_count;
  } else {
    have_fresh_fix = true;
  }

  if (have_fresh_fix) {
    /* Snapshot the live mailbox, then replace its GNSS epoch count with the
     * record number. The flash CRC is computed by the logger when it
     * serializes the record. */
    *record = *latest;
    record->sequence = ++record_sequence;

    /* LoRa payload: fix + record number. Still filled so LoRa output can be
     * restored, but unused while output goes to serial. */
    rf->fix = record->fix;
    rf->sequence = record->sequence;

    ++telemetry_stats.record_count;
    GPIOA->BSRR = (1U << 16); // status LED off
  } else {
    ++telemetry_stats.no_lock_count;
    last_no_lock_ms = now;
    GPIOA->BSRR = (1U << 0); // status LED on
  }

  /* Output goes to the USART2 serial console (LoRa is not used). */
  if (!serial_telemetry_ready()) {
    ++telemetry_stats.skipped_output_unready_count;
  } else if (!(have_fresh_fix ? serial_send_record(record)
                              : serial_send_no_lock())) {
    ++telemetry_stats.tx_queue_failed_count;
  } else {
    ++telemetry_stats.tx_queued_count;
    if (!have_fresh_fix)
      ++telemetry_stats.no_lock_tx_queued_count;
  }
  return have_fresh_fix;
}
