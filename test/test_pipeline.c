#include "gps_stream.h"
#include "hardware.h"
#include "telemetry.h"
#include "serial_telemetry.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

test_gpio_t test_gpioa;
/* Stand-ins for the USART2 serial output. output_ready = false acts like a
 * LOG_DUMP owning the port; queue_ok = false like a full TX buffer. */
static bool output_ready = true, queue_ok = true;
static uint32_t send_calls;
static uint32_t no_lock_calls;
static gps_mailbox_t last_sent;
bool serial_telemetry_ready(void) { return output_ready; }
bool serial_send_record(const gps_mailbox_t *record) {
  ++send_calls;
  last_sent = *record;
  return queue_ok;
}
bool serial_send_no_lock(void) {
  ++no_lock_calls;
  return queue_ok;
}

static void put32(uint8_t *p, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8U * i));
}
static void checksum(uint8_t *p) {
  uint8_t a = 0, b = 0;
  for (unsigned i = 2; i < 98; ++i) { a += p[i]; b += a; }
  p[98] = a; p[99] = b;
}
static void frame(uint8_t *p, uint32_t tow) {
  memset(p, 0, PACKET_SIZE);
  p[0] = 0xB5; p[1] = 0x62; p[2] = 1; p[3] = 7; p[4] = 92;
  put32(p + 6, tow);
  p[26] = 3; p[27] = 1;
  put32(p + 30, (uint32_t)-868055040);
  put32(p + 34, 361432112);
  checksum(p);
}
static unsigned feed(gps_stream_t *s, gps_mailbox_t *box,
                     const uint8_t *p, unsigned length, uint32_t now) {
  unsigned updates = 0;
  for (unsigned i = 0; i < length; ++i) {
    updates += gps_stream_feed(s, p[i], now, box);
    assert(s->used < PACKET_SIZE);
  }
  return updates;
}
static void test_stream(void) {
  gps_stream_t s;
  gps_mailbox_t box;
  uint8_t p[PACKET_SIZE], next[PACKET_SIZE];
  frame(p, 1000);
  for (unsigned split = 1; split < PACKET_SIZE; ++split) {
    gps_stream_init(&s); memset(&box, 0, sizeof(box));
    assert(feed(&s, &box, p, split, 0) == 0);
    assert(feed(&s, &box, p + split, PACKET_SIZE - split, 10) == 1);
    assert(box.fix.i_tow_ms == 1000 && box.sequence == 1);
  }
  gps_stream_init(&s); memset(&box, 0, sizeof(box));
  const uint8_t noise[] = {0, 0x62, 0xB5, 0xB5, 0, 0xB5};
  feed(&s, &box, noise, sizeof(noise), 0);
  assert(feed(&s, &box, p, sizeof(p), 1) == 1);

  /* Other variable-length UBX messages are skipped, including a payload
   * containing an entire valid-looking NAV-PVT frame.
   */
  uint8_t other[308] = {0xB5, 0x62, 2, 0x15, 0x2C, 1};
  frame(next, 1100);
  memcpy(other + 50, next, sizeof(next));
  assert(feed(&s, &box, other, sizeof(other), 2) == 0);
  assert(s.skipped_message_count == 1);
  assert(feed(&s, &box, next, sizeof(next), 3) == 1);

  /* ACK/NAK for CFG-VALSET are counted; one split across calls still counts,
   * and a NAV-PVT straight after an ACK is not lost. */
  gps_stream_init(&s); memset(&box, 0, sizeof(box));
  assert(feed(&s, &box, ubx_cfg_nav_pvt_ram_ack, 4, 0) == 0);
  assert(feed(&s, &box, ubx_cfg_nav_pvt_ram_ack + 4, 6, 0) == 0);
  assert(s.cfg_ack_count == 1 && s.cfg_nak_count == 0);
  const uint8_t nak[10] = {0xB5, 0x62, 0x05, 0x00, 0x02, 0x00,
                           0x06, 0x8A, 0x97, 0xBC};
  feed(&s, &box, nak, sizeof(nak), 0);
  assert(s.cfg_ack_count == 1 && s.cfg_nak_count == 1);
  assert(s.skipped_message_count == 0 && s.checksum_error_count == 0);
  uint8_t ack_then_fix[10 + PACKET_SIZE];
  memcpy(ack_then_fix, ubx_cfg_nav_pvt_ram_ack, 10);
  memcpy(ack_then_fix + 10, p, PACKET_SIZE);
  assert(feed(&s, &box, ack_then_fix, sizeof(ack_then_fix), 0) == 1);
  assert(s.cfg_ack_count == 2);
  /* An ACK for a different message is skipped, not counted as ours. */
  const uint8_t other_ack[10] = {0xB5, 0x62, 0x05, 0x01, 0x02, 0x00,
                                 0x06, 0x8B, 0x99, 0xC2};
  feed(&s, &box, other_ack, sizeof(other_ack), 0);
  assert(s.cfg_ack_count == 2 && s.skipped_message_count == 1);
  /* A corrupted ACK is rejected by its checksum. */
  uint8_t bad_ack[10];
  memcpy(bad_ack, ubx_cfg_nav_pvt_ram_ack, 10);
  bad_ack[7] ^= 1;
  feed(&s, &box, bad_ack, sizeof(bad_ack), 0);
  assert(s.cfg_ack_count == 2 && s.checksum_error_count == 1);

  /* nav_pvt_count counts every checksum-valid NAV-PVT, with or without a fix
   * and including duplicates, but not corrupted frames or other messages. */
  gps_stream_init(&s); memset(&box, 0, sizeof(box));
  assert(feed(&s, &box, p, sizeof(p), 0) == 1 && s.nav_pvt_count == 1);
  feed(&s, &box, p, sizeof(p), 1);               /* duplicate iTOW */
  assert(s.nav_pvt_count == 2 && s.duplicate_fix_count == 1);
  frame(next, 1100); next[26] = 0; checksum(next); /* fixType 0: no fix */
  feed(&s, &box, next, sizeof(next), 2);
  assert(s.nav_pvt_count == 3 && s.invalid_fix_count == 1);
  next[50] ^= 1;                                  /* corrupted */
  feed(&s, &box, next, sizeof(next), 3);
  assert(s.nav_pvt_count == 3 && s.checksum_error_count == 1);
  feed(&s, &box, ubx_cfg_nav_pvt_ram_ack, 10, 4);
  assert(s.nav_pvt_count == 3);
  frame(next, 1100); /* restore: later tests reuse next */

  /* Dropped or inserted payload/checksum bytes must not lose the next fix. */
  for (unsigned cut = 6; cut < PACKET_SIZE; ++cut) {
    gps_stream_init(&s); memset(&box, 0, sizeof(box));
    feed(&s, &box, p, cut, 0);
    feed(&s, &box, p + cut + 1, PACKET_SIZE - cut - 1, 0);
    assert(feed(&s, &box, next, sizeof(next), 1) == 1);
    assert(box.fix.i_tow_ms == 1100);
  }
  for (unsigned insert = 6; insert < PACKET_SIZE; ++insert) {
    gps_stream_init(&s); memset(&box, 0, sizeof(box));
    feed(&s, &box, p, insert, 0);
    gps_stream_feed(&s, 0xA3, 0, &box);
    feed(&s, &box, p + insert, PACKET_SIZE - insert, 0);
    assert(feed(&s, &box, next, sizeof(next), 1) == 1);
  }

  gps_stream_init(&s); memset(&box, 0, sizeof(box));
  p[50] ^= 1;
  assert(feed(&s, &box, p, sizeof(p), 0) == 0);
  assert(s.checksum_error_count == 1);
  p[50] ^= 1;
  const uint8_t huge[] = {0xB5, 0x62, 2, 3, 0xFF, 0xFF};
  feed(&s, &box, huge, sizeof(huge), 1);
  assert(s.framing_error_count == 1);
  assert(feed(&s, &box, p, sizeof(p), 2) == 1);

  gps_stream_init(&s); memset(&box, 0, sizeof(box));
  feed(&s, &box, p, 50, 0);
  assert(feed(&s, &box, next, sizeof(next), GPS_FRAME_TIMEOUT_MS) == 1);
  assert(s.framing_error_count == 1);

  /* A malformed length in a different UBX header cannot stall forever. */
  gps_stream_init(&s);
  const uint8_t long_header[] = {0xB5, 0x62, 2, 3, 0xFF, 0x0F};
  feed(&s, &box, long_header, sizeof(long_header), 0);
  assert(feed(&s, &box, p, sizeof(p), GPS_FRAME_TIMEOUT_MS) == 1);

  /* Bad-fix messages invalidate immediately; duplicates never refresh age. */
  assert(gps_stream_fix_fresh(&s, GPS_FRAME_TIMEOUT_MS));
  uint32_t saved_time = s.last_fix_ms, saved_sequence = box.sequence;
  assert(feed(&s, &box, p, sizeof(p), saved_time + 1000) == 0);
  assert(s.last_fix_ms == saved_time && box.sequence == saved_sequence);
  assert(!gps_stream_fix_fresh(&s, saved_time + GPS_FIX_MAX_AGE_MS));
  frame(next, 1200); next[26] = 0; checksum(next);
  feed(&s, &box, next, sizeof(next), saved_time + 1001);
  assert(!s.fix_available && s.invalid_fix_count == 1);
  frame(next, 1300);
  assert(feed(&s, &box, next, sizeof(next), saved_time + 1002) == 1);
  gps_stream_reset(&s);
  assert(!gps_stream_fix_fresh(&s, saved_time + 1003));

  gps_stream_init(&s);
  uint32_t near_wrap = UINT32_MAX - 100U;
  assert(feed(&s, &box, p, sizeof(p), near_wrap) == 1);
  assert(gps_stream_fix_fresh(&s, near_wrap + GPS_FIX_MAX_AGE_MS - 1U));
  assert(!gps_stream_fix_fresh(&s, near_wrap + GPS_FIX_MAX_AGE_MS));
  assert(!gps_stream_feed(NULL, 0, 0, &box));
  assert(!gps_stream_feed(&s, 0, 0, NULL));
}

static void test_tick(void) {
  gps_stream_t s;
  gps_stream_init(&s);
  gps_mailbox_t latest = {0}, record = {0};
  gps_transmit_t rf = {0};
  /* No fix since boot: no-lock waits for NO_LOCK_INTERVAL_MS, then repeats at it. */
  assert(!telemetry_tick(&s, &latest, 0, &record, &rf));
  assert(no_lock_calls == 0 && telemetry_stats.tick_count == 0);
  assert(!telemetry_tick(&s, &latest, 1000, &record, &rf));
  assert(telemetry_stats.skipped_no_fix_count == 1 && send_calls == 0);
  assert(no_lock_calls == 1 && telemetry_stats.no_lock_tx_queued_count == 1);
  assert(telemetry_stats.record_count == 0); /* No flash record without lock. */
  assert(!telemetry_tick(&s, &latest, 1999, &record, &rf));
  assert(no_lock_calls == 1 && telemetry_stats.tick_count == 1);

  uint8_t p[PACKET_SIZE];
  /* Several epochs between calls still produce one record for the latest. */
  for (unsigned i = 0; i < 10; ++i) {
    frame(p, i * 100U);
    assert(feed(&s, &latest, p, sizeof(p), 1000U + i * 100U) == 1);
  }
  assert(latest.sequence == 10 && telemetry_stats.record_count == 0);
  assert(telemetry_tick(&s, &latest, 1950, &record, &rf));
  assert(record.sequence == 1 && latest.sequence == 10);
  assert(rf.sequence == 1 && last_sent.sequence == 1);
  assert(rf.fix.i_tow_ms == 900 && send_calls == 1);
  /* The RF payload carries exactly the record's fix. */
  assert(memcmp(&rf.fix, &record.fix, sizeof(rf.fix)) == 0);
  assert(memcmp(&rf.fix, &latest.fix, sizeof(rf.fix)) == 0);
  /* The same epoch is acted on only once. */
  assert(!telemetry_tick(&s, &latest, 1960, &record, &rf));
  assert(send_calls == 1 && telemetry_stats.record_count == 1);
  assert(telemetry_stats.tick_count == 2);

  /* While a dump owns USART2 the record is still made (and logged) but no
   * line is queued. */
  output_ready = false;
  frame(p, 1000);
  assert(feed(&s, &latest, p, sizeof(p), 2000) == 1);
  assert(telemetry_tick(&s, &latest, 2000, &record, &rf));
  assert(record.sequence == 2);
  assert(telemetry_stats.skipped_output_unready_count == 1 && send_calls == 1);
  frame(p, 1100);
  assert(feed(&s, &latest, p, sizeof(p), 3000) == 1);
  assert(telemetry_tick(&s, &latest, 3000, &record, &rf));
  assert(record.sequence == 3 && telemetry_stats.skipped_output_unready_count == 2);
  output_ready = true; queue_ok = false;
  frame(p, 1200);
  assert(feed(&s, &latest, p, sizeof(p), 4000) == 1);
  assert(telemetry_tick(&s, &latest, 4000, &record, &rf));
  assert(record.sequence == 4 && telemetry_stats.tx_queue_failed_count == 1);
  queue_ok = true;

  /* No new epoch: still fresh just before the age limit, stale at it. */
  gps_mailbox_t saved = record;
  gps_transmit_t saved_rf = rf;
  assert(!telemetry_tick(&s, &latest, 4000 + GPS_FIX_MAX_AGE_MS - 1U, &record, &rf));
  assert(no_lock_calls == 1 && telemetry_stats.skipped_stale_count == 0);
  assert(!telemetry_tick(&s, &latest, 4000 + GPS_FIX_MAX_AGE_MS, &record, &rf));
  assert(telemetry_stats.skipped_stale_count == 1 && no_lock_calls == 2);
  assert(memcmp(&record, &saved, sizeof(record)) == 0);
  assert(memcmp(&rf, &saved_rf, sizeof(rf)) == 0);
  /* An unusable NAV-PVT is not a new epoch; no-lock keeps its 1 s pacing. */
  frame(p, 1300); p[26] = 0; checksum(p);
  feed(&s, &latest, p, sizeof(p), 5600);
  assert(latest.sequence == 13);
  assert(!telemetry_tick(&s, &latest, 5601, &record, &rf));
  assert(telemetry_stats.skipped_no_fix_count == 1 && no_lock_calls == 2);
  assert(!telemetry_tick(&s, &latest, 6500, &record, &rf));
  assert(telemetry_stats.skipped_no_fix_count == 2);
  assert(telemetry_stats.record_count == 4 && telemetry_stats.tx_queued_count == 4);
  assert(no_lock_calls == 3 && telemetry_stats.no_lock_count == 3);
  assert(telemetry_stats.no_lock_tx_queued_count == 3);
  assert(memcmp(&record, &saved, sizeof(record)) == 0);
  assert(memcmp(&rf, &saved_rf, sizeof(rf)) == 0);

  /* No-lock uses the same output guard; it is never queued during a dump. */
  output_ready = false;
  assert(!telemetry_tick(&s, &latest, 7500, &record, &rf));
  assert(no_lock_calls == 3 && telemetry_stats.skipped_output_unready_count == 3);
  assert(!telemetry_tick(&s, &latest, 8500, &record, &rf));
  assert(no_lock_calls == 3 && telemetry_stats.skipped_output_unready_count == 4);
  output_ready = true; queue_ok = false;
  assert(!telemetry_tick(&s, &latest, 9500, &record, &rf));
  assert(no_lock_calls == 4 && telemetry_stats.tx_queue_failed_count == 2);
  queue_ok = true;
  assert(!telemetry_tick(&s, &latest, 10500, &record, &rf));
  assert(no_lock_calls == 5 && telemetry_stats.no_lock_tx_queued_count == 4);
  assert(telemetry_stats.record_count == 4);
  assert(memcmp(&record, &saved, sizeof(record)) == 0);
  assert(memcmp(&rf, &saved_rf, sizeof(rf)) == 0);

  /* Reacquiring lock switches back to GPS at once, without waiting for pacing. */
  frame(p, 1400);
  assert(feed(&s, &latest, p, sizeof(p), 10600) == 1);
  assert(telemetry_tick(&s, &latest, 10601, &record, &rf));
  assert(record.sequence == 5);
  assert(last_sent.fix.i_tow_ms == 1400 && last_sent.sequence == 5);
  assert(telemetry_stats.record_count == 5 && no_lock_calls == 5);

  /* A UART fault in the same batch as a new epoch: reported once as no-lock
   * straight away, then not retried. */
  frame(p, 1500);
  assert(feed(&s, &latest, p, sizeof(p), 11600) == 1);
  gps_stream_reset(&s);
  assert(!telemetry_tick(&s, &latest, 11601, &record, &rf));
  assert(no_lock_calls == 6 && telemetry_stats.record_count == 5);
  assert(!telemetry_tick(&s, &latest, 11602, &record, &rf));
  assert(no_lock_calls == 6);

  /* A UART fault between epochs reports no-lock on the next allowed call. */
  frame(p, 1600);
  assert(feed(&s, &latest, p, sizeof(p), 12600) == 1);
  assert(telemetry_tick(&s, &latest, 12601, &record, &rf));
  assert(record.sequence == 6 && no_lock_calls == 6);
  gps_stream_reset(&s);
  assert(!telemetry_tick(&s, &latest, 12650, &record, &rf));
  assert(no_lock_calls == 7);
}

int main(void) {
  test_stream();
  test_tick();
  puts("Pipeline tests passed: framing, byte loss/insertion, other UBX messages, "
       "freshness, fix loss, one record per new epoch, sequences, RF payload, serial "
       "output skips, paced no-lock status without log records, UART faults, "
       "CFG ACK/NAK, NAV-PVT count, lock recovery.");
}
