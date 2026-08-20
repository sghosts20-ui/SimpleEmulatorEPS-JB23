/*
 * Suzuki Jimny JB23 EPS signal emulator (ATtiny13A)
 *
 * PB0 (pin 5) — RPM  ~33 Hz, GPIO LOW ~3 ms  (NPN off → линия +12 V)
 * PB1 (pin 6) — VSS  частота от TARGET_SPEED_KMH или от потенциометра
 *
 * Опционально (#define VAR_TORQ):
 *   PB3 (pin 2, ADC3) — переменник → 4 ступени скорости
 *   PB4 (pin 3)       — один WS2812: цвет = ступень
 *   #define INV_VAR_TORQ — инверсия АЦП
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

/* Раскомментировать для стенда с потенциометром + WS2812: */
/* #define VAR_TORQ */
/* #define INV_VAR_TORQ */

#define TARGET_RPM        1000u
#define TARGET_SPEED_KMH     2u

#define RPM_HZ            ((uint16_t)((TARGET_RPM * 2u) / 60u))
#define RPM_PULSE_US      3000u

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

#ifdef VAR_TORQ
/* PB3 = ADC3 = DIP pin 2. Концы переменника: +5V и GND, движок → pin 2. */
#define PIN_POT           PB3
#define ADC_CH_POT        3u
/* PB4 = DIP pin 3 — DIN одного WS2812 (GND/ +5V общие). */
#define PIN_LED           PB4

#define SPEED_SECTIONS    4u
#define ADC_BAND          256u
/* Ширина «мёртвой зоны» на границе (в каждую сторону от 256/512/768). */
#define ADC_HYST          96u
/* Опрос не чаще ~6 мс (loop будит таймер каждые 100 µс). */
#define ADC_POLL_DIV      64u
/* Сколько подряд «голосов» за соседнюю ступень, прежде чем сменить. */
#define SECTION_CONFIRM   6u

/*
 * Ступени с ощутимым шагом по assist (см. README):
 *   2  — стоянка / макс. усиление
 *  20  — двор / медленный город
 *  45  — город
 * 100  — трасса / мин. усиление
 */
static const uint8_t speed_kmh[SPEED_SECTIONS] = { 2u, 20u, 45u, 100u };

/* GRB, приглушено (~15–20/255), чтобы не грузить 78L05. */
static const uint8_t led_g[SPEED_SECTIONS] = {  0u, 20u,  0u, 18u };
static const uint8_t led_r[SPEED_SECTIONS] = {  0u,  0u, 20u, 18u };
static const uint8_t led_b[SPEED_SECTIONS] = { 20u,  0u,  0u, 18u };
#endif

static volatile uint16_t rpm_phase_ticks;
static volatile uint16_t vss_phase_ticks;
static uint16_t rpm_period_ticks;
static uint16_t rpm_high_ticks;
static volatile uint16_t vss_period_ticks;
static volatile uint16_t vss_high_ticks;

#ifdef VAR_TORQ
static uint8_t speed_section;
static uint8_t adc_poll_div;
static uint8_t pending_section;
static uint8_t confirm_cnt;
#endif

static uint16_t vss_period_for_kmh(uint8_t kmh) {
  /* f = kmh * 21 / 30  →  period = TICK_HZ * 30 / (kmh * 21) */
  uint16_t num = (uint16_t)kmh * 21u;
  if (num < 1u) num = 1u;
  return (uint16_t)((TICK_HZ * VSS_HZ_DEN + num / 2u) / num);
}

static void apply_vss_kmh(uint8_t kmh) {
  uint16_t period = vss_period_for_kmh(kmh);
  uint16_t high   = (uint16_t)((period * VSS_DUTY_PERCENT) / 100u);
  if (high < 1u) high = 1u;
  if (high >= period) high = period - 1u;

  cli();
  vss_period_ticks = period;
  vss_high_ticks   = high;
  if (vss_phase_ticks >= period) {
    vss_phase_ticks = 0;
  }
  sei();
}

static void compute_rpm_timing(void) {
  rpm_period_ticks = (uint16_t)((TICK_HZ + RPM_HZ / 2u) / RPM_HZ);
  rpm_high_ticks   = (uint16_t)((RPM_PULSE_US + TICK_US / 2u) / TICK_US);
  if (rpm_high_ticks < 1u) rpm_high_ticks = 1u;
  if (rpm_high_ticks >= rpm_period_ticks) rpm_high_ticks = rpm_period_ticks - 1u;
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

#ifdef VAR_TORQ
static void adc_init(void) {
  DDRB &= ~(1 << PIN_POT);
  PORTB &= ~(1 << PIN_POT);

  ADMUX  = (uint8_t)ADC_CH_POT;
  ADCSRA = (1 << ADEN) | (1 << ADPS2) | (1 << ADPS1);
}

static uint16_t adc_read(void) {
  ADCSRA |= (1 << ADSC);
  while (ADCSRA & (1 << ADSC)) {
  }
  return ADC;
}

/*
 * Один байт WS2812, MSB first. Тайминг под 9.6 МГц internal.
 * На время посылки IRQ выключены снаружи (~30 µс на RGB).
 */
static void ws2812_byte(uint8_t v) {
  for (uint8_t mask = 0x80u; mask != 0u; mask >>= 1) {
    if (v & mask) {
      asm volatile(
        "sbi %[port], %[pin]\n\t"
        "nop\n\t""nop\n\t""nop\n\t""nop\n\t""nop\n\t""nop\n\t""nop\n\t"
        "cbi %[port], %[pin]\n\t"
        "nop\n\t""nop\n\t"
        :
        : [port] "I" (_SFR_IO_ADDR(PORTB)), [pin] "I" (PIN_LED)
      );
    } else {
      asm volatile(
        "sbi %[port], %[pin]\n\t"
        "nop\n\t""nop\n\t"
        "cbi %[port], %[pin]\n\t"
        "nop\n\t""nop\n\t""nop\n\t""nop\n\t""nop\n\t"
        :
        : [port] "I" (_SFR_IO_ADDR(PORTB)), [pin] "I" (PIN_LED)
      );
    }
  }
}

static void ws2812_show(uint8_t section) {
  uint8_t g = led_g[section];
  uint8_t r = led_r[section];
  uint8_t b = led_b[section];

  cli();
  ws2812_byte(g);
  ws2812_byte(r);
  ws2812_byte(b);
  sei();

  /* latch >50 µс, линия уже LOW; IRQ RPM/VSS ок */
  for (uint8_t i = 0; i < 180u; i++) {
    asm volatile("nop");
  }
}

static void led_init(void) {
  DDRB  |= (1 << PIN_LED);
  PORTB &= ~(1 << PIN_LED);
}

static uint8_t section_from_adc(uint16_t adc, uint8_t cur) {
  /*
   * Schmitt: вверх только выше границы+HYST, вниз только ниже границы−HYST.
   * На границе 256 при HYST=96: вверх ≥352, вниз <160 → окно 192 LSB без дребезга.
   */
  if (cur < SPEED_SECTIONS - 1u) {
    uint16_t up = (uint16_t)(cur + 1u) * ADC_BAND + ADC_HYST;
    if (adc >= up) return cur + 1u;
  }
  if (cur > 0u) {
    uint16_t edge = (uint16_t)cur * ADC_BAND;
    if (edge > ADC_HYST) {
      if (adc < edge - ADC_HYST) return cur - 1u;
    } else if (adc < edge) {
      return cur - 1u;
    }
  }
  return cur;
}

static void pot_update_speed(void) {
  if (++adc_poll_div < ADC_POLL_DIV) {
    return;
  }
  adc_poll_div = 0;

  uint16_t adc = adc_read();
  /* второй сэмпл и среднее — гасим одиночные выбросы АЦП */
  adc = (uint16_t)((adc + adc_read()) / 2u);
#ifdef INV_VAR_TORQ
  adc = 1023u - adc;
#endif

  uint8_t next = section_from_adc(adc, speed_section);
  if (next == speed_section) {
    pending_section = speed_section;
    confirm_cnt = 0;
    return;
  }

  if (next != pending_section) {
    pending_section = next;
    confirm_cnt = 1u;
    return;
  }

  if (++confirm_cnt < SECTION_CONFIRM) {
    return;
  }

  confirm_cnt = 0;
  speed_section = next;
  apply_vss_kmh(speed_kmh[speed_section]);
  ws2812_show(speed_section);
}
#endif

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

  compute_rpm_timing();

#ifdef VAR_TORQ
  adc_init();
  led_init();
  speed_section = 0;
  pending_section = 0;
  confirm_cnt = 0;
  adc_poll_div = 0;
  apply_vss_kmh(speed_kmh[0]);
#else
  apply_vss_kmh((uint8_t)TARGET_SPEED_KMH);
#endif

  cli();
  timer0_init();
  sei();

#ifdef VAR_TORQ
  ws2812_show(0);
#endif
}

void loop() {
#ifdef VAR_TORQ
  pot_update_speed();
#endif
  set_sleep_mode(SLEEP_MODE_IDLE);
  sleep_enable();
  sleep_cpu();
  sleep_disable();
}
