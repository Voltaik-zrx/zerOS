#include <zerox/timer.h>
#include <zerox/idt.h>
#include <zerox/pic.h>
#include <zerox/io.h>
#include <zerox/proc.h>

#define PIT_CHANNEL0 0x40
#define PIT_COMMAND  0x43
#define PIT_BASE_HZ  1193182u

static volatile uint32_t ticks;

static void timer_irq(struct regs *r)
{
    UNUSED(r);
    ticks++;
    sched_timer_tick();
}

void timer_init(uint32_t frequency)
{
    uint32_t divisor = PIT_BASE_HZ / frequency;
    if (divisor == 0) {
        divisor = 1;
    }
    if (divisor > 65535) {
        divisor = 65535;
    }

    outb(PIT_COMMAND, 0x36); /* channel 0, lobyte/hibyte, mode 3 */
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFF));
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFF));

    ticks = 0;
    irq_register(0, timer_irq);
    pic_unmask(0);
}

uint32_t timer_ticks(void)
{
    return ticks;
}

uint32_t timer_uptime_ms(void)
{
    return ticks * (1000u / TIMER_HZ);
}
