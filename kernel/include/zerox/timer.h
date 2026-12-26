#ifndef ZEROX_TIMER_H
#define ZEROX_TIMER_H

#include <zerox/types.h>

#define TIMER_HZ 100

void timer_init(uint32_t frequency);
uint32_t timer_ticks(void);
uint32_t timer_uptime_ms(void);

#endif
