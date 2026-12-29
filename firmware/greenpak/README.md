# GreenPAK watchdog (U5, SLG46826V)

If the band's firmware hangs, this chip switches the pulse LEDs off after 1 second and restarts the processor after 8. It is a circuit, not a program, so it cannot hang with the rest.

<p align="center"><img src="../../docs/images/greenpak/greenpak-circuit.svg" alt="The circuit inside the chip: two timers watch the kicks, an AND gate switches the light supply, a one-shot resets the processor" width="100%"></p>

| File | |
|---|---|
| [`loop0_greenpak.hex`](loop0_greenpak.hex) | The chip file, 256 bytes, Intel HEX. **This is the original** |
| [`loop0_greenpak.txt`](loop0_greenpak.txt) | Every setting in it: bits, value, meaning |
| [`loop0_greenpak_go_configure.txt`](loop0_greenpak_go_configure.txt) | The same bytes as a list that Renesas's Go Configure can import |
| [`loop0_greenpak_programmer/`](loop0_greenpak_programmer) | Arduino sketch: writes the chip, reads it back, tests every function. `gpak.c` has no hardware in it, so another processor can use it too |

## See it work, no chip needed

```bash
cd firmware/tests
make greenpak                       # every fault case, at the slowest, usual and fastest clock
./test_greenpak watchdog.vcd        # the curves below, for GTKWave or any other VCD viewer
```

The simulation knows only the 256 bytes, not what we meant by them. It also checks that every copy of the chip file is the same.

<p align="center"><img src="../../docs/images/greenpak/greenpak-hang.svg" alt="The kicks stop at 6 s, the light goes off at 7 s, the reset comes at 14 s" width="100%"></p>

## Look at it in Go Configure

1. Install [Go Configure Software Hub](https://www.renesas.com/en/software-tool/go-configure-software-hub) from Renesas and start a new SLG46826V project.
2. File → Import → Import NVM, and choose `loop0_greenpak_go_configure.txt`. The program draws the blocks and the wires.
3. To simulate: Debug → Software Simulation. Set VDD to 3.7 V and VDD2 to 1.8 V, put a 330 kΩ resistor from pin 2 to ground as on the board, and a square wave on pin 13.

The project file itself is not here: the licence of Go Configure does not allow publishing designs made with it without Renesas's written approval. Our file was made without it, from the datasheet.

## Put it on a real chip

[What to buy, wiring, steps and test](../../docs/greenpak.md). A finished program for the ESP32, without Arduino: [`ready-to-flash`](../ready-to-flash/README.md#greenpak).

**It was never tried on a real chip.** If you do it, please [tell me](https://github.com/Het-Bhavsar/loop0/issues) what the sketch's test said.
