#include "timer.h"

static volatile uint32_t ms_ticks = 0;
static volatile bool timer2_pending = false;
volatile uint32_t timer2_ticks = 0;
volatile uint32_t timer2_coalesced_tick_count = 0;

void timer2_init_1hz(void) {
  NVIC_DisableIRQ(TIM2_IRQn);
  RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
  (void)RCC->APB1ENR;

  RCC->APB1RSTR |= RCC_APB1RSTR_TIM2RST;
  RCC->APB1RSTR &= ~RCC_APB1RSTR_TIM2RST;

  /* Current hardwareInit: HSE=25MHz, APB1 prescaler=1.
   * Update rate = 25000000 / (24999 + 1) / (999 + 1) = 1 Hz.
   * Recalculate these divisors if the timer input clock changes.
   */
  TIM2->CR1 = TIM_CR1_URS | TIM_CR1_ARPE; // Update request source and Auto-reload preload enable
  TIM2->PSC = 24999U; // prescaler
  TIM2->ARR = 999U;
  TIM2->EGR = TIM_EGR_UG; /* Load PSC/ARR before starting. */
  TIM2->SR = 0U;          /* Discard initialization update flags. */
  TIM2->CNT = 0U;

  timer2_pending = false;
  timer2_ticks = 0U;
  timer2_coalesced_tick_count = 0U;
  TIM2->DIER = TIM_DIER_UIE; // Only the update interrupt is enabled
  // "The update event is sent when the counter reaches the overflow (or 
  // underflow when downcounting) and if the UDIS bit equals 0 in the TIMx_CR1 
  // register" [ref. rm0430 pg 463]. UDIS = Update Disable [507]
  NVIC_ClearPendingIRQ(TIM2_IRQn);
  NVIC_SetPriority(TIM2_IRQn, 10U);
  NVIC_EnableIRQ(TIM2_IRQn);
  TIM2->CR1 |= TIM_CR1_CEN;
}

void TIM2_IRQHandler(void) {
  if (TIM2->SR & TIM_SR_UIF) { 
    // If there is an Update interrupt flag, an update interrupt is pending
    //
    TIM2->SR = 0U; /* TIM2 is dedicated to update interrupts. */
    ++timer2_ticks;
    if (timer2_pending) {
      ++timer2_coalesced_tick_count;
    }
    timer2_pending = true;
  }
}

/*
 * returns true if at least 1 tick of 1Hz TIM2 (1 s) has passed 
 * since the last time this method returned true
 */
bool timer2_take_tick(void) {
  /* Atomically consume the flag so an ISR cannot set it between
   * a foreground read and clear. Multiple pending ticks coalesce.
   */
  uint32_t primask = __get_PRIMASK();
  __disable_irq();
  bool pending = timer2_pending;
  timer2_pending = false;
  __set_PRIMASK(primask);
  return pending;
}

void SysTick_Handler(void) { ++ms_ticks; }

uint32_t now_ms(void) { return ms_ticks; }

void delay_ms(uint32_t duration) {
  uint32_t start = now_ms();

  while ((uint32_t)(now_ms() - start) < duration) {
    // SysTick and UART interrupts continue running.
  }
}
