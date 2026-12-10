# Enclosure

Snap-fit dongle case, 61.65 x 31.1 x 24.2 mm. **Not printed yet.** Same scheme as the USBGPIB-STM32 case (same GPIB
plug, window, screwless bottom and print settings) on the 7 mm shorter board, so both halves are new.

<img src="renders/overview.png" alt="Enclosure views" width="800">

| File | Use |
|---|---|
| `bottom.3mf`, `top.3mf` | **slice these**: already in print orientation (bottom floor-down, top roof-down) |
| `*.stl` | the same parts as STL, in print orientation |
| `*.step` | CAD, in assembly position |

- **D2** (status LED): seen through a 2.2 mm hole in the roof, at the end of a light tube.
- **J1** (USB-C): 13 x 7.2 mm pocket in the right wall; a brace in the top half holds the receptacle.
- **J2** (ISP jumper header) and **J4** (debug header), not fitted: no openings; take the top off to reach them. A
  running adapter enters the bootloader over USB, so J2 is only for recovery.

## Print settings (Prusa, PETG, 0.4 mm nozzle)
| Setting | Value | Why |
|---|---|---|
| Profile | PrusaSlicer system PETG profile for your printer | temperatures, cooling, speeds |
| Layer height | 0.20 mm (first layer 0.20) | standard; nothing in the case needs finer |
| Perimeters | 4 | 2 mm walls print solid; snap lip stays strong |
| Top / bottom solid layers | 5 / 4 | |
| Infill | 20 % gyroid | little infill area; walls carry the load |
| Supports | **off** | none needed |
| Brim | off | chamfered bed edges, small parts |
| Bed | textured PEI (smooth PEI: glue stick as a release layer, PETG can bond too hard) | |
| Seam | aligned | lands on a rounded corner |

## Hardware and assembly
1. No screws. Board into the bottom half: J3's feet (threaded, or soldered board-lock prongs) sit in the pockets of the
   two columns under them.
2. Press the top half on until the five snaps click. To open: pry the seam apart with a thin blade (the snaps are 45° both ways).

## Fit test
Before the full print, the generator can write two cut-down test pieces (`fit-test/`: USB-C corner, right snap and
prong boss; `fit-test-led/`: LED tube, west post, left snap), each with a `README.md` checklist.
