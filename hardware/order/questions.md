# Questions for the board makers

Send with the zip of the board. Nothing here has been sent.

## Main and sensor board: NextPCB first
They publish HDI, rigid-flex, assembly from one piece, and buying from DigiKey, which has the processor. JLCPCB has neither the processor nor rigid-flex.

> I need one working set of two boards, fabricated and assembled, shipped to Ontario, Canada. How few can I order of each?
> 1. Can you buy the parts in the BOM from DigiKey, Newark and LCSC? U1 (AMA4B2KP-KXR) is at DigiKey.
> 2. Please send placement previews for approval, and X-ray pictures of U1.
> 3. What are your dates around Chinese New Year, and what goes on the invoice: description, tariff code, value?

**Main board**, 18.4 × 27.7 × 0.8 mm, 8 layers, HDI 2+4+2, ENIG

> 1. Do you accept the hole spans L1-L2, L1-L3, L3-L6 (buried), L6-L8, L7-L8 and through, as in the drill files?
> 2. 0.25 mm pads on 0.10 mm laser holes and 0.30 mm on 0.15 mm buried holes, also under a BGA of 0.35 mm pitch?
> 3. Four pairs of holes of different nets are 0.229 to 0.238 mm apart, and one buried hole is 0.325 mm from the edge. Accepted?
> 4. Please send the layer stack. Layer 1 to 2 must be 0.07 to 0.10 mm after pressing, for the antenna.
> 5. How thick is the finished inner copper, and do 0.08 mm tracks hold on it?
> 6. Who makes the panel for assembly? Parts sit on both sides.

**Sensor board**, 4 layers, rigid-flex, 0.4 mm

> 1. Do you accept 0.08 mm tracks, and 0.15 mm holes in 0.30 mm pads (ring 0.076 mm)?
> 2. Copper 0.2 mm from the edge, and holes 0.5 mm from the bend? Only the tail bends, from the board's edge to the plug, and only layers 2 and 3 run through it.
> 3. Do you open the cover over the plug's pads?
> 4. Do you assemble it on both sides, with 0201 parts and a WLCSP of 0.40 mm pitch?
> 5. LED4: pin 1 is the cathode. Please confirm it in the preview.

If NextPCB says no to one of them: main board at JLCPCB (send them U1, or have them buy it first), sensor board at PCBWay (5 pieces at least).

## Coil and charger: JLCPCB

> Coil: 27.4 × 29.9 mm, 2-layer flex, 0.2 mm, 1 oz, rolled annealed copper. Do you accept 0.25 mm holes in 0.50 mm pads?

The charger touches no limit. Order 5 boards, 2 assembled. RT1 and the cell are not in the files: you solder them.
