#include "serial_telemetry.h"
#include "log.h"
#include "usart_board.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

usart_t uart1, uart2;
volatile logger_status_t logger_status;
static char sent[256];
static uint32_t sent_len;
static bool allow_write = true;

bool usart_write(usart_t *port, const uint8_t *data, uint32_t len) {
  assert(port == &uart2);
  if (!allow_write) return false;
  assert(len < sizeof(sent));
  memcpy(sent, data, len);
  sent[len] = '\0';
  sent_len = len;
  return true;
}
bool usart_read(usart_t *port, uint8_t *data, uint32_t len) {
  (void)port; (void)data; (void)len;
  return false;
}

int main(void) {
  gps_mailbox_t r = {
    .unix_time_ms = UINT64_C(1794066506899),
    .fix = {
      .i_tow_ms = 575324900, .latitude_e7 = 364614667,
      .longitude_e7 = -865237469, .altitude_msl_mm = 196102,
      .velocity_north_mm_s = -85, .velocity_east_mm_s = 181,
      .velocity_down_mm_s = 0, .horizontal_accuracy_mm = 935,
      .vertical_accuracy_mm = 1050, .fix_type = 3, .satellites_used = 14,
      .fix_flags = 13, .time_valid_flags = 7,
    },
    .sequence = 163,
  };
  assert(serial_send_record(&r));
  assert(strcmp(sent, "GPS,163,1794066506899,575324900,364614667,-865237469,"
                      "196102,-85,181,0,935,1050,3,14,13,7\r\n") == 0);

  /* Extremes: zero, INT32_MIN/MAX, UINT32_MAX, UINT64_MAX, uint8 255. */
  gps_mailbox_t e = {0};
  e.unix_time_ms = UINT64_MAX;
  e.sequence = UINT32_MAX;
  e.fix.latitude_e7 = INT32_MIN;
  e.fix.longitude_e7 = INT32_MAX;
  e.fix.horizontal_accuracy_mm = UINT32_MAX;
  e.fix.fix_flags = 255;
  assert(serial_send_record(&e));
  assert(strcmp(sent, "GPS,4294967295,18446744073709551615,0,-2147483648,"
                      "2147483647,0,0,0,0,4294967295,0,0,0,255,0\r\n") == 0);

  assert(serial_send_no_lock());
  assert(strcmp(sent, "NO LOCK FOUND\r\n") == 0 && sent_len == 15);

  /* A full TX buffer is reported, not hidden. */
  allow_write = false;
  assert(!serial_send_record(&r) && !serial_send_no_lock());
  allow_write = true;
  assert(!serial_send_record(NULL));

  /* USART2 belongs to the dump while it runs. */
  logger_status = LOGGER_DUMPING;
  assert(!serial_telemetry_ready());
  logger_status = LOGGER_RECORDING;
  assert(serial_telemetry_ready());

  puts("Serial telemetry tests passed: GPS line format, negative and extreme "
       "values, no-lock line, full TX buffer, dump ownership of USART2.");
}
