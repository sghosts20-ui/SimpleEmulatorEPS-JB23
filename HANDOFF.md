# Handoff: SimpleEmulatorEPS-JB23

> Обновлено: 2026-08-21  
> Remote: https://github.com/sghosts20-ui/SimpleEmulatorEPS-JB23.git  
> Чат: EPS Jimny JB23 (не JB74/CAN), ATtiny13A, опционально VAR_TORQ (потенциометр + WS2812).

---

## Задача

Сэмулировать **RPM + VSS** на входах ЭУР **JB23** (K6A).  
По умолчанию стенд: **1000 об/мин** + **2 км/ч**.  
Опционально (`VAR_TORQ`): крутилка → 4 ступени скорости + один WS2812.

JB74 — CAN, не этот проект. Опора: мануал K6A / EPS Swift–Ignis той же эпохи.

---

## Источники

- ECM K6A: [Inspection of ECM](http://suzukijimny.automotive-manuals.com/S8R70A1124059.html)  
  - E118-12 BRN — 2 имп/оборот, **3000 об = 100 Гц**, HIGH 2–4 мс, 8–14 В  
  - E119-19 YEL/GRN — **21 имп/с @ 30 км/ч**, **2548 имп/км**  
- EPS Swift: E52-12 BRN RPM, E52-4 VSS; C1121/C1122/C1123  
- Assist = **torque sensor + VSS** (мануал P/S); RPM — «мотор жив» / DTC  
- Карта \(f(v)\): литература EPS, не OEM JB23 — см. [README.md](README.md)

| | Частота | Форма на линии ЭУР |
|--|---------|---------------------|
| 1000 об/мин | 33.3 Гц | HIGH ~3 мс |
| 2 км/ч | 1.4 Гц | 50% duty |
| 100 км/ч | 70 Гц | 50% duty |

Без момента на руле ЭУР молчит — норма.

---

## Железо

- ATtiny13A, 78L05 TO-92, 105 (1 µФ) до и после.  
- BC547, pull-up **4.6 кОм к +12 В**, база **1 кОм**.  
- RESET **1 кОм к +5 В**. RSTDISBL не палить.  
- Фьюзы: **lfuse `7A`**, hfuse `FF`, lock `FF`. CKDIV8 off.  
- **`VAR_TORQ`:** потенциометр PB3 (pin 2), WS2812×1 DIN → PB4 (pin 3), питание LED с +5 V.

Схема и таблица ступеней — [README.md](README.md).

---

## Код

Файл [`jb23-eps-emulator/jb23-eps-emulator.ino`](jb23-eps-emulator/jb23-eps-emulator.ino).

- `TIM0_COMPA_vect` / `TIMSK`, тик 100 µс, `uint16_t`.  
- GPIO инвертирован под NPN.  
- Без `VAR_TORQ`: фиксированный `TARGET_SPEED_KMH`.  
- С `VAR_TORQ`: ступени **2 / 20 / 45 / 100** км/ч, цвета синий→зелёный→красный→белый.  
- Антидребезг: Schmitt ±96 LSB, опрос ~6 мс, 6 подтверждений.  
- `INV_VAR_TORQ` — зеркало АЦП.  
- WS2812: bit-bang, `cli` ~30 µс только при смене ступени.

Arduino: ATTinyCore, 9.6 MHz internal. Не звать `millis()`.  
После ISP вынуть из программатора.

---

## Что осталось / стенд

1. Спаять `VAR_TORQ` (крутилка + WS2812) при необходимости.  
2. Проверить коллекторы: RPM — узкий **+12 В ~3 мс**.  
3. ЭУР: IG+12, GND, BRN, VSS; крутить руль с нагрузкой на вал.  
4. Если не встаёт: RPM → VSS → момент на руле.  
5. На ступенях 20/45/100 руль должен заметно тяжелеть.

Не обязательно: TVS на 12 В (долгая езда по борту).
