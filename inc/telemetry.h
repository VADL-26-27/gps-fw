#ifndef TELEMETRY_H_
#define TELEMETRY_H_

#include "gps_stream.h"

typedef struct {
  uint32_t tick_count; /* Calls that acted: new epochs plus no-lock reports. */
  uint32_t record_count;
  uint32_t skipped_no_fix_count;
  uint32_t skipped_stale_count;
  uint32_t skipped_output_unready_count; /* USART2 owned by a LOG_DUMP */
  uint32_t tx_queue_failed_count;        /* USART2 TX buffer full */
  uint32_t tx_queued_count;              /* lines queued: records + no-lock */
  uint32_t no_lock_count; /* Ticks with absent, unusable or stale GNSS. */
  uint32_t no_lock_tx_queued_count;
} telemetry_stats_t;

extern volatile telemetry_stats_t telemetry_stats;

/* Minimum time between NO LOCK FOUND attempts while there is no fresh fix. */
#define NO_LOCK_INTERVAL_MS 1000U

/* Call on every main-loop pass, after the GNSS bytes have been fed.
 * Acts once per new GNSS epoch (latest->sequence changed): with a fresh usable
 * fix it takes a snapshot, queues a GPS line on the USART2 serial console and
 * returns true; record/rf then hold the new snapshot, ready for logging
 * regardless of whether the line could be queued.
 * A new epoch that is not usable (e.g. discarded after a UART fault), and any
 * call while the fix is not fresh, takes the no-lock path instead, at most once
 * per NO_LOCK_INTERVAL_MS: it queues a NO LOCK FOUND line, turns the
 * status LED on and returns false, leaving both outputs unchanged so main never
 * logs a stale/no-lock record. All other calls do nothing and return false.
 * record->sequence numbers the snapshots (from 1); it replaces the GNSS epoch
 * count copied from latest.
 */
bool telemetry_tick(const gps_stream_t *stream, const gps_mailbox_t *latest,
                    uint32_t now, gps_mailbox_t *record, gps_transmit_t *rf);

#endif
