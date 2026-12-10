#ifndef SERIAL_TELEMETRY_H_
#define SERIAL_TELEMETRY_H_

#include "gps.h"
#include <stdbool.h>

/* Telemetry as text lines on USART2 (115200 8N1), for a serial monitor.
 *
 * Record line, all integers, comma separated, CR LF terminated:
 *   GPS,sequence,unix_time_ms,i_tow_ms,latitude_e7,longitude_e7,
 *   altitude_msl_mm,velocity_north_mm_s,velocity_east_mm_s,velocity_down_mm_s,
 *   horizontal_accuracy_mm,vertical_accuracy_mm,fix_type,satellites_used,
 *   fix_flags,time_valid_flags
 * No-lock line:
 *   NO LOCK FOUND
 *
 * USART2 is shared with the logging commands; lines interleave with command
 * replies. Main loop only.
 */

/* False while a LOG_DUMP binary stream owns USART2; send nothing then. */
bool serial_telemetry_ready(void);
/* Queues one record line. False (nothing queued) if the TX buffer is full. */
bool serial_send_record(const gps_mailbox_t *record);
/* Queues the no-lock line. False (nothing queued) if the TX buffer is full. */
bool serial_send_no_lock(void);

#endif // SERIAL_TELEMETRY_H_
