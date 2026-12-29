# Build one band

Boards made and assembled by PCBWay, plastic printed at home, the rest mostly from China. Shipped to Ontario. Prices were seen on 28 and 29 December 2026, at 1.434 CAD per USD.

**In short:** about **4,050 to 8,100 CAD** with tax. Nine tenths of that is the boards. PCBWay has to say yes first: the main and the sensor board go past limits on its own pages.

> No LOOPØ has ever been built. Expect the first one to need repairs. Nobody wears it, or touches its electrodes while it is powered, before the [safety list](open-items.md#safety-before-anyone-wears-or-touches-a-powered-band) is done.

## What it costs

| CAD | Low | High | How sure |
|---|---|---|---|
| Main board, 5 bare | 1,577 | 2,438 | Estimate. The calculator says 1,189, but for a simpler build-up |
| Sensor board, 5 bare | 574 | 1,291 | Estimate. No calculator price for rigid-flex |
| Coil and charger board, 5 bare each | 250 | 250 | Calculator |
| Assembly of the three boards | 307 | 986 | Low is the calculator |
| Parts on the boards | 426 | 1,205 | Low: 2 sets at shop prices. High: 5 sets and 50 % on top |
| Courier | 42 | 100 | Low is the calculator |
| **Boards together** | **3,176** | **6,270** | |
| Printing, material only | 3 | 8 | 12 g of parts. New bottles of black and clear resin: about 65 |
| Cells, motor, ferrite, metal, screws, band, glue | 195 | 559 | Shop prices; freight and metal parts are guesses |
| Tools: probe, programmers, bench supply | 209 | 284 | Shop prices. 0 if you have them |
| HST 13 %, courier's customs fee | 486 | 976 | |
| **Together** | **4,069** | **8,097** | |

Every line, with shop and warning: [`costs.csv`](../hardware/order/costs.csv).

**Cheaper:** ask JLCPCB for the main board and the coil too. Its calculator said 406 USD plus two fees by quote for five main boards, and 25 USD for the coil, where PCBWay says 829 plus and 112. JLCPCB has no rigid-flex, so the sensor board stays at PCBWay.

## Who makes what

| | Where |
|---|---|
| All four boards, their parts, assembly | PCBWay |
| Plastic | Your own printer, below |
| Both cells | YDL, Dongguan. Ask first for the length with protection board (22.5 mm at most) and the safety papers |
| Motor, thermistor, ferrites | DigiKey and Newark Canada. LCSC is out of the motor, and cheap ferrite is a gamble |
| Metal parts | Sheet from AliExpress, cut by hand, or a photo-etching firm |
| Debug probe | SEGGER |
| Screws, band, resin, small tools | AliExpress |

## Printing at home
- **Use a resin printer.** Walls go down to 0.51 mm and the light guides are 3 mm³: too fine for a filament printer. `pack_base`, `pack_lid` and `pack_button` also work in PETG.
- Tough resin for `frame`, black for the other dark parts, clear for `optical_window`, `light_guide_*`, `light_window_*` and `pack_light_rod`. Polish the clear ones.
- The design asks for PA12. **Resin is more brittle:** pull a printed frame at the hooks of the band until it breaks, and print a new one for the band.
- **Printer resin is not made for skin.** Fine for fit and bench tests. For a band that is worn, have the parts that touch the wrist (`skin_plate`, `frame`, `bar_insert`, `lock_tab`) printed in PA12 by a service.
- `pack_grip_strip` and `pack_slide_pad`: cut them from soft sheet.

## In this order
Each step can stop the project, so the cheap ones come first.

1. **Ask.** Send [the questions](../hardware/order/questions.md) and ask YDL about the cell. Early January: Chinese New Year is on 6 February 2027.
2. **Case and cell.** Print the parts and order the cell. Put the cell in the pod. Pull a frame at the hooks of the band until it breaks.
3. **Charger and coil.** The cheapest boards, and they test the least certain part, the charging. Flash the charger, connect the coil to a load, and tune C11, C13.
4. **Main and sensor board.** Only after the written yes. Approve the placement preview yourself: LED4, every diode, U1.
5. **Metal parts and the rest**, when the boards work.

## Boards arrive: before anything else

1. Main board alone, no cell, 3.8 V with a 50 mA limit at J2. **Plus is pad 1.** Measure 1.8 V first.
2. Measure between J1 pin 4 and land T22: under 1 ohm. That is the repaired VBUS line.
3. Flash `band.hex`, version 0.13.1 or later, over SWDIO (land T40), SWCLK (T38), GND and 1.8 V (T1). [How](../firmware/ready-to-flash/README.md). Never erase the whole chip.
4. The watchdog chip U5, below. Until it is programmed the pulse LEDs stay off.
5. Sensor board: plug J1 in the right way round. Compare pin 1 of both plugs with the drawings before you press. **Turned round, the supplies still meet, but the motor lands on ground and the signals cross.** Whether the plug lets you is not known.

Then go on with [Putting a band together](build-and-test.md#putting-a-band-together).

## The watchdog chip U5
The [guide](greenpak.md) programs it before assembly. For one band that means a socket for about 120 dollars and sending the chip to the board maker. Two other ways:

- **Solder it later.** Have U5 left off, program it on a socket or on fine wires, and solder it with hot air. Sure to work with the chip, hard to solder.
- **Program it on the finished board. Not tried by anyone.** A blank chip wants 0.7 × its supply for a high, and at least 2.5 V to be written. At exactly 2.5 V that is 1.75 V, just under the board's 1.8 V.
  - No cell. 2.50 V with a 50 mA limit on VSYS (land T17). Hold the processor in reset: T13 to ground.
  - ESP32 through a level shifter that works at 1.8 V, on SCL (T15) and SDA (T29). **Never 3.3 V on these lands.**
  - Use `p` only. The sketch's `t` drives five more lines and would need shifters there too.
  - If it does not answer, take the first way.

## Customs
- Bare and assembled boards: no duty, 13 % HST, and a fee of the courier (DHL: 18.50 or 3 %). No surtax on circuit boards was found, but the legal list could not be opened. Look again before you order.
- By post: nothing up to 20 CAD, above that HST and 9.95 for Canada Post.
- Bare stainless sheet from China carries a 25 % surtax, for private people too. On one sheet that is a dollar or two.
- Loose lithium cells may not go by ordinary post. Take a seller with a courier line for batteries.
