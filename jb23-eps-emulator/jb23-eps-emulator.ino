/*
 * Suzuki Jimny JB23 EPS signal emulator (ATtiny13A)
 *
 * PB0 (pin 5) — RPM  ~33 Hz, GPIO LOW ~3 ms  (NPN off → линия +12 V)
 * PB1 (pin 6) — VSS  ~1.4 Hz, ~50%
 *
 * GPIO инвертирован под NPN+pull-up 12 В: LOW на ноге = HIGH на линии ЭУР.
 *
 * Fuse: lfuse 0x7A (9.6 MHz internal, CKDIV8 off), hfuse 0xFF
 * Do not use delay()/millis()/micros() — Timer0 is ours.
 */

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/sleep.h>

#ifndef TIMSK
#define TIMSK TIMSK0
#endif

#define TARGET_RPM        1000u
#define TARGET_SPEED_KMH     2u

#define RPM_HZ            ((uint16_t)((TARGET_RPM * 2u) / 60u))
#define RPM_PULSE_US      3000u

#define VSS_HZ_NUM        ((uint16_t)(TARGET_SPEED_KMH * 21u))
#define VSS_HZ_DEN        30u
#define VSS_DUTY_PERCENT  50u

#ifndef F_CPU
#define F_CPU 9600000UL
#endif

#define TICK_US           100u
#define TICK_HZ           (1000000u / TICK_US)
#define OCR_TICK          ((uint8_t)((F_CPU / 8u / TICK_HZ) - 1u))

#define PIN_RPM           PB0
#define PIN_VSS           PB1

static volatile uint16_t rpm_phase_ticks;
static volatile uint16_t vss_phase_ticks;
static uint16_t rpm_period_ticks;
static uint16_t rpm_high_ticks;
static uint16_t vss_period_ticks;
static uint16_t vss_high_ticks;

static void compute_timing(void) {
  rpm_period_ticks = (uint16_t)((TICK_HZ + RPM_HZ / 2u) / RPM_HZ);
  rpm_high_ticks   = (uint16_t)((RPM_PULSE_US + TICK_US / 2u) / TICK_US);
  if (rpm_high_ticks < 1u) rpm_high_ticks = 1u;
  if (rpm_high_ticks >= rpm_period_ticks) rpm_high_ticks = rpm_period_ticks - 1u;

  vss_period_ticks = (uint16_t)((TICK_HZ * VSS_HZ_DEN + VSS_HZ_NUM / 2u) / VSS_HZ_NUM);
  vss_high_ticks   = (uint16_t)((vss_period_ticks * VSS_DUTY_PERCENT) / 100u);
  if (vss_high_ticks < 1u) vss_high_ticks = 1u;
  if (vss_high_ticks >= vss_period_ticks) vss_high_ticks = vss_period_ticks - 1u;
}

static void timer0_init(void) {
  TCCR0A = 0;
  TCCR0B = 0;
  TCNT0  = 0;

  TCCR0A = (1 << WGM01);
  OCR0A  = OCR_TICK;
  TIMSK  = (1 << OCIE0A);
  TCCR0B = (1 << CS01);
}

ISR(TIM0_COMPA_vect) {
  /* NPN invert: GPIO LOW → коллектор +12 V (импульс как у ECM) */
  if (rpm_phase_ticks < rpm_high_ticks) {
    PORTB &= ~(1 << PIN_RPM);
  } else {
    PORTB |= (1 << PIN_RPM);
  }
  if (++rpm_phase_ticks >= rpm_period_ticks) {
    rpm_phase_ticks = 0;
  }

  if (vss_phase_ticks < vss_high_ticks) {
    PORTB &= ~(1 << PIN_VSS);
  } else {
    PORTB |= (1 << PIN_VSS);
  }
  if (++vss_phase_ticks >= vss_period_ticks) {
    vss_phase_ticks = 0;
  }
}

void setup() {
  DDRB |= (1 << PIN_RPM) | (1 << PIN_VSS);
  PORTB |= (1 << PIN_RPM) | (1 << PIN_VSS);

  compute_timing();

  cli();
  timer0_init();
  sei();
}

void loop() {
  set_sleep_mode(SLEEP_MODE_IDLE);
  sleep_enable();
  sleep_cpu();
  sleep_disable();
}
