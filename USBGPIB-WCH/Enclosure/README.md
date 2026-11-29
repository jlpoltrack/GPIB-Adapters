# Enclosure

Snap-fit dongle case, 61.65 x 31.1 x 24.2 mm. **Not printed yet.** Same scheme as the USBGPIB-STM32 case (same GPIB
plug, window, screws and print settings) on the 7 mm shorter board, so both halves are new.

<img src="renders/overview.png" alt="Enclosure views" width="800">

| File | Use |
|---|---|
| `bottom.3mf`, `top.3mf` | **slice these**: already in print orientation (bottom floor-down, top roof-down) |
| `*.step` | CAD, in assembly position |

- **SW1** (ROM bootloader button): a flexure tab in the roof with a stem down to the switch; press the dimple.
- **D2** (status LED): seen through a 2.2 mm hole in the roof, at the end of a light tube.
- **J1** (USB-C): 13 x 7.2 mm pocket in the right wall; a brace in the top half holds the receptacle.
- **J4** (debug header, not fitted): no opening; take the top off to reach it.

## Print settings (Prusa, PETG, 0.4 mm nozzle)
| Setting | Value | Why |
|---|---|---|
| Profile | PrusaSlicer system PETG profile for your printer | temperatures, cooling, speeds |
| Layer height | 0.20 mm (first layer 0.20) | the counterbore bridge layers are modelled 0.2 thick |
| Perimeters | 4 | 2 mm walls print solid; snap lip stays strong |
| Top / bottom solid layers | 5 / 4 | |
| Infill | 20 % gyroid | little infill area; walls carry the load |
| Supports | **off** | none needed: only the counterbores' two-layer bridges |
| Brim | off | chamfered bed edges, small parts |
| Bed | textured PEI (smooth PEI: glue stick as a release layer, PETG can bond too hard) | |
| Seam | aligned | lands on a rounded corner |

## Hardware and assembly
1. 2 x **#4-40 UNC x 5/16" pan-head** screws (J3's feet are 4-40 threaded: Norcomp hardware option 00).
2. Board into the bottom half, then the screws from below through the case and the PCB into J3's feet.
3. Press the top half on until the five snaps click. To open: pry the seam apart with a thin blade (the snaps are 45° both ways).

## Fit test
Before the full print, the generator can write two cut-down test pieces (`fit-test/`: USB-C corner, right snap and
screw boss; `fit-test-back/`: LED tube, button tab, back snap), each with a `README.md` checklist.
