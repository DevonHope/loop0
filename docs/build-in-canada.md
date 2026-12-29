# Build one band in Canada

Boards made and assembled abroad, everything else from Canadian shops where one exists. Prices and stock were seen on 28 December 2026.

**In short:** possible. Every part can be bought. Two things are open: a board maker's written yes to the main and the sensor board, and the band's cell, which no Canadian shop was found to sell.

> No LOOPØ has ever been built. Expect the first one to need repairs. Nobody wears it, or touches its electrodes while it is powered, before the [safety list](open-items.md#safety-before-anyone-wears-or-touches-a-powered-band) is done.

## What it costs
Rough, in CAD at 1.40 per USD (assumed). Most of it is not a quote.

| | CAD | From |
|---|---|---|
| Main board, 5 made, 2 assembled | 1,000 to 1,700 | JLCPCB's calculator: 569 bare, plus two fees "by quote". Rest estimated |
| Sensor board, 5 made and assembled | 500 to 2,200 | No public price |
| Coil and charger board | 180 to 380 | Calculator, assembly estimated |
| Courier, customs fee | 100 to 200 | Estimated |
| HST, 13 % of the lines above | 230 to 580 | No duty on circuit boards |
| Printed and etched parts | 200 to 600 | Guess. Upload the files for a price |
| Cells, motor, ferrite, screws, resin | 150 | Shop prices |
| Tools: probe, supply, two ESP32 | 275 | Shop prices. Less if you have them |
| **Together** | **about 2,600 to 6,100** | |

## Who makes what

| | Where |
|---|---|
| Main and sensor board | NextPCB, if they say yes. They assemble from one piece and buy from DigiKey, which has the processor. Second choice: JLCPCB and PCBWay |
| Coil, charger board | JLCPCB |
| Chips the board maker cannot get, motor, thermistor, ferrite | DigiKey Canada, Newark Canada. Both may ship from the US |
| Plastic | Tempus 3D, Trail BC |
| Metal | Shimifrez, Vaughan ON |
| Cell of the pack | Canadian Batteries |
| Cell of the band | Abroad |

The full list with order codes: [`buy-in-canada.csv`](../hardware/order/buy-in-canada.csv).

## In this order
Each step can stop the project, so the cheap ones come first.

1. **Ask.** Send [the questions](../hardware/order/questions.md) and ask LiPol for the cell with its papers. Early January: Chinese New Year is on 6 February 2027.
2. **Case and cell.** Order the printed parts and the cell. Put the cell in the pod. Pull a frame at the hooks of the band until it breaks.
3. **Charger and coil.** The cheapest boards, and they test the least certain part, the charging. Flash the charger, connect the coil to a load, and tune C11, C13.
4. **Main and sensor board.** Only after the written yes. Approve the placement preview yourself: LED4, every diode, U1.
5. **Metal parts and the rest**, when the boards work.

## Boards arrive: before anything else

1. Main board alone, no cell, 3.8 V with a 50 mA limit at J2. **Plus is pad 1.** Measure 1.8 V first.
2. Measure between J1 pin 4 and land T22: under 1 ohm. That is the repaired VBUS line.
3. Flash `band.hex` over SWDIO (land T40), SWCLK (T38), GND and 1.8 V (T1). [How](../firmware/ready-to-flash/README.md). Never erase the whole chip.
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
Bare and assembled boards: no duty, 13 % HST, and a fee of the courier (DHL: 18.50 or 3 %). No surtax on circuit boards was found, but the legal list could not be opened. Look again before you order.
