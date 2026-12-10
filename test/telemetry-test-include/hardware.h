#ifndef TEST_HARDWARE_H
#define TEST_HARDWARE_H
/* Host stand-in for inc/hardware.h: telemetry.c only writes the status LED. */
#include <stdint.h>
typedef struct {
  volatile uint32_t BSRR;
} test_gpio_t;
extern test_gpio_t test_gpioa;
#define GPIOA (&test_gpioa)
#endif
