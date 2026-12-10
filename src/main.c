#include "hardware.h"
#include "timer.h"
#include "usart_board.h"
#include "spi_board.h"
#include "gps.h"
#include "gps_stream.h"
#include "telemetry.h"
#include "logging_control.h"
#include "log.h"
#include <stdbool.h>

/* GNSS (UBX NAV-PVT): UART5, PB13 TX, PB12 RX, 38400 8N1.
 * LoRa RAK (RUI3 AT firmware): USART1, PA9 TX, PA10 RX, 115200 8N1.
 *   Currently disabled; see main().
 * USART2 console: PA2 TX, PA3 RX, 115200 8N1. Logging commands and the
 *   GPS / NO LOCK FOUND telemetry lines (format in serial_telemetry.h).
 */
gps_stream_t gnss;
gps_transmit_t rfPacket;
gps_mailbox_t currFix;
gps_mailbox_t
    logPacket; /* Last snapshot; unchanged until the next new usable epoch. */
volatile uint32_t gnss_uart_fault_count;
volatile uint32_t
    logging_sample_count; /* Successfully queued snapshots; not flash writes. */
static uint32_t gnss_rx_errors;
static uint32_t gnss_rx_drops;

/* Time after boot (SysTick start) before the GNSS config is first sent,
 * giving the module time to start up. */
#define GNSS_CONFIG_DELAY_MS 150U
/* How long to wait for the ACK before sending the config again. */
#define GNSS_CONFIG_ACK_TIMEOUT_MS 500U
/* Once configured, no NAV-PVT for this long means the module has probably
 * reset (e.g. brownout) and lost its RAM config: send it again. */
#define GNSS_NAV_PVT_SILENCE_MS 3000U

typedef enum {
  GNSS_CONFIG_WAIT_BOOT, /* before GNSS_CONFIG_DELAY_MS */
  GNSS_CONFIG_SEND,      /* send when the UART5 TX buffer has room */
  GNSS_CONFIG_WAIT_ACK,  /* sent; waiting for ACK, NAK or timeout */
  GNSS_CONFIG_DONE       /* ACK received; watching for NAV-PVT silence */
} gnss_config_state_t;

/* Debugger-visible status of the GNSS configuration. */
volatile gnss_config_state_t gnss_config_state = GNSS_CONFIG_WAIT_BOOT;
volatile uint32_t gnss_config_attempts; /* configs sent */
volatile uint32_t gnss_config_naks;     /* attempts answered with a NAK */
volatile uint32_t gnss_config_timeouts; /* attempts with no answer in time */
volatile uint32_t gnss_config_silence_resends; /* reconfigs after NAV-PVT stopped */
static uint32_t gnss_config_sent_ms;
static uint32_t gnss_acks_at_send, gnss_naks_at_send;
static uint32_t gnss_nav_pvt_seen;    /* gnss.nav_pvt_count last observed */
static uint32_t gnss_nav_pvt_seen_ms; /* when it last changed (or DONE began) */

/* Sends the NAV-PVT config GNSS_CONFIG_DELAY_MS after boot and repeats it
 * every GNSS_CONFIG_ACK_TIMEOUT_MS, or straight after a NAK, until the module
 * ACKs it. Once configured, if no NAV-PVT (fix or not) arrives for
 * GNSS_NAV_PVT_SILENCE_MS, the module is assumed to have reset and lost its
 * RAM config, so it is sent again. Non-blocking; call every main-loop pass.
 * ACK/NAK and NAV-PVT are detected by the GNSS parser in poll_gnss().
 */
static void configure_gnss(void) {
  uint32_t now = now_ms();
  switch (gnss_config_state) {
  case GNSS_CONFIG_WAIT_BOOT:
    if (now >= GNSS_CONFIG_DELAY_MS) {
      gnss_config_state = GNSS_CONFIG_SEND;
    }
    break;

  case GNSS_CONFIG_SEND:
    if (usart_write(&uart5, ubx_cfg_nav_pvt_ram,
                    (uint32_t)sizeof(ubx_cfg_nav_pvt_ram))) {
      ++gnss_config_attempts;
      gnss_config_sent_ms = now;
      /* Only an ACK/NAK counted after this point answers this attempt. */
      gnss_acks_at_send = gnss.cfg_ack_count;
      gnss_naks_at_send = gnss.cfg_nak_count;
      gnss_config_state = GNSS_CONFIG_WAIT_ACK;
    }
    break;

  case GNSS_CONFIG_WAIT_ACK:
    if (gnss.cfg_ack_count != gnss_acks_at_send) {
      /* Start the silence timer now, so NAV-PVT has the full window to start. */
      gnss_nav_pvt_seen = gnss.nav_pvt_count;
      gnss_nav_pvt_seen_ms = now;
      gnss_config_state = GNSS_CONFIG_DONE;
    } else if (gnss.cfg_nak_count != gnss_naks_at_send) {
      ++gnss_config_naks;
      gnss_config_state = GNSS_CONFIG_SEND;
    } else if ((uint32_t)(now - gnss_config_sent_ms) >=
               GNSS_CONFIG_ACK_TIMEOUT_MS) {
      ++gnss_config_timeouts;
      gnss_config_state = GNSS_CONFIG_SEND;
    }
    break;

  case GNSS_CONFIG_DONE:
    if (gnss.nav_pvt_count != gnss_nav_pvt_seen) {
      gnss_nav_pvt_seen = gnss.nav_pvt_count;
      gnss_nav_pvt_seen_ms = now;
    } else if ((uint32_t)(now - gnss_nav_pvt_seen_ms) >=
               GNSS_NAV_PVT_SILENCE_MS) {
      ++gnss_config_silence_resends;
      gnss_config_state = GNSS_CONFIG_SEND;
    }
    break;

  default:
    break;
  }
}

static bool gnss_uart_fault(void) {
  if (gnss_rx_errors == uart5.rx_error_count &&
      gnss_rx_drops == uart5.rx_drop_count) {
    return false;
  }
  gnss_rx_errors = uart5.rx_error_count;
  gnss_rx_drops = uart5.rx_drop_count;
  ++gnss_uart_fault_count;
  gps_stream_reset(&gnss);
  return true;
}

/* Reads up to BUFFER_SIZE bytes from the UART5 RX ring buffer (non-blocking)
 * and feeds them to the GNSS parser, which updates currFix on each new epoch.
 * If a UART fault occurred since the last call, the bytes read in this call
 * are dropped instead of parsed.
 */
static void poll_gnss(void) {
  uint8_t byte;
  bool discard = gnss_uart_fault();
  /* A bounded amount of work lets radio replies and SPI continue running. */
  for (uint32_t budget = BUFFER_SIZE; budget != 0U; --budget) {
    if (!usart_read(&uart5, &byte, 1U)) {
      break;
    }
    if (!discard) {
      gps_stream_feed(&gnss, byte, now_ms(), &currFix);
    }
  }
  /* An error arising during this batch also invalidates its candidate fix. */
  gnss_uart_fault();
}

int main(void) {
  hardwareInit();
  board_usart_init();
  logging_control_init();
  board_spi_init();
  logger_init(&flash);
  gps_stream_init(&gnss);
  /* LoRa disabled: telemetry goes to the USART2 serial console instead.
   * To restore it, call lora_init() here and lora_poll() in the loop, and
   * send through lora.h in telemetry_tick(). */

  /* GNSS outputs at 1 Hz. Each new fresh, usable epoch is logged to SPI flash
   * and printed as a GPS line on USART2; without one, NO LOCK FOUND is printed
   * once per second.
   */
  while (1) {
    spi_poll(&spi1);
    flash_poll(&flash);
    logger_poll();
    logging_control_poll();

    configure_gnss();
    poll_gnss();

    if (telemetry_tick(&gnss, &currFix, now_ms(), &logPacket, &rfPacket)) {
      if (logging_enabled && logger_enqueue(&logPacket)) {
        ++logging_sample_count;
      }
    }
  }
}
