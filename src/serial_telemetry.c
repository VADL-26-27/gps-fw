#include "serial_telemetry.h"
#include "log.h"
#include "usart_board.h"
#include <stddef.h>
#include <string.h>

/* Longest record line: 16 fields of at most 20 digits/sign, separators, CR LF. */
#define LINE_MAX 192U

/* Appends the decimal digits of v at buf[*len]. No terminator. */
static void put_u64(char *buf, uint32_t *len, uint64_t v) {
  char digits[20];
  uint32_t n = 0U;
  do {
    digits[n++] = (char)('0' + (char)(v % 10U));
    v /= 10U;
  } while (v != 0U);
  while (n != 0U) {
    buf[(*len)++] = digits[--n];
  }
}

/* Appends v in decimal, with a leading '-' when negative. */
static void put_i32(char *buf, uint32_t *len, int32_t v) {
  if (v < 0) {
    buf[(*len)++] = '-';
    put_u64(buf, len, (uint64_t)(-(int64_t)v)); /* safe for INT32_MIN */
  } else {
    put_u64(buf, len, (uint64_t)v);
  }
}

static void put_sep(char *buf, uint32_t *len) { buf[(*len)++] = ','; }

bool serial_telemetry_ready(void) { return logger_status != LOGGER_DUMPING; }

bool serial_send_record(const gps_mailbox_t *record) {
  if (record == NULL) {
    return false;
  }
  const gps_fix_t *f = &record->fix;
  char line[LINE_MAX];
  uint32_t len = 0U;

  memcpy(line, "GPS", 3U);
  len = 3U;
  put_sep(line, &len); put_u64(line, &len, record->sequence);
  put_sep(line, &len); put_u64(line, &len, record->unix_time_ms);
  put_sep(line, &len); put_u64(line, &len, f->i_tow_ms);
  put_sep(line, &len); put_i32(line, &len, f->latitude_e7);
  put_sep(line, &len); put_i32(line, &len, f->longitude_e7);
  put_sep(line, &len); put_i32(line, &len, f->altitude_msl_mm);
  put_sep(line, &len); put_i32(line, &len, f->velocity_north_mm_s);
  put_sep(line, &len); put_i32(line, &len, f->velocity_east_mm_s);
  put_sep(line, &len); put_i32(line, &len, f->velocity_down_mm_s);
  put_sep(line, &len); put_u64(line, &len, f->horizontal_accuracy_mm);
  put_sep(line, &len); put_u64(line, &len, f->vertical_accuracy_mm);
  put_sep(line, &len); put_u64(line, &len, f->fix_type);
  put_sep(line, &len); put_u64(line, &len, f->satellites_used);
  put_sep(line, &len); put_u64(line, &len, f->fix_flags);
  put_sep(line, &len); put_u64(line, &len, f->time_valid_flags);
  line[len++] = '\r';
  line[len++] = '\n';

  return usart_write(&uart2, (const uint8_t *)line, len);
}

bool serial_send_no_lock(void) {
  static const char line[] = "NO LOCK FOUND\r\n";
  return usart_write(&uart2, (const uint8_t *)line, sizeof(line) - 1U);
}
