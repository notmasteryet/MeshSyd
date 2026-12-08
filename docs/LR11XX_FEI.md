# LR11xx LoRa frequency error (FEI): how the register was found

**Result:** the LR1121 (LR11xx) keeps the LoRa frequency error of the last received packet in register
`0x00F20484`, bits 0..19, two's complement. Scaling is the same as the SX126x's (undocumented) FEI register:

    Hz = 1.55 * raw / (1600 / BW_kHz)          (BW 62.5 kHz: 0.0605 Hz per unit)

Read it with `ReadRegMem32` right after `readData()`, before RX restarts. Implemented in the MeshCore fork as
`CustomLR1121::getFreqErrorHz()` (used by `CustomLR1121Wrapper::readFreqError()`).
Neither Semtech's LR11xx documentation nor RadioLib (7.8.1: `LR11x0::getFrequencyError()` is a TODO returning 0)
has it.

## Why look there
The LR11xx LoRa modem is a relative of the SX126x (RadioLib already writes LR11xx registers at `0x00F2xxxx` whose
purpose matches SX126x registers, e.g. `0x00F20414` SF6/SX127x compatibility). The SX126x's FEI is a 20-bit
register at `0x076B` (RadioLib `SX126x::getFrequencyError()`), so the LR11xx very likely has the same value somewhere
in its register memory.

## Method (passive: both receivers only listen)
1. Two receivers side by side hear the same packets: the CYD (LR1121) and the pocket (SX1262, whose FEI is known).
2. Debug builds with `-D MESHSYD_FEI_PROBE` (the probe code is the fork tag `meshsyd-fei-probe` = `4892dde9`, not
   on `meshsyd-patches`: check that out in `meshcore/` and add an env extending `*_meshsyd` with the flag):
   - both print `FEI <hash> len rssi snr fei` for every received packet; `<hash>` = FNV-1a of the raw packet, so the
     two logs can be joined;
   - the LR1121 also reads `0x00F20000..0x00F207FF` and `0x00F30000..0x00F301FF` (`ReadRegMem32`) after each packet
     and prints the words that changed (`REG <hash> addr=value ...`). Block reads fail if any word in the block is
     unmapped, so failed blocks are re-read word by word once; 203 of the 640 words are readable.
3. `tools/fei_probe.py capture` logs both USB serials; `analyze` joins by hash and, for every readable word and bit
   field (widths 8..32, signed/unsigned), correlates it with the SX1262 FEI.
4. Transmitters with different crystals give different FEIs (more senders = a better fit).

## Data (2026-12-08, 910.525 MHz, BW 62.5, SF7; logs in `docs/fei-data/2026-12-08/`)
| sender | SX1262 FEI | SX1262 raw | LR1121 `0x00F20484` | LR1121 raw (20-bit) |
|---|---|---|---|---|
| A (3 packets) | −104.6 Hz | −1728 | `000FFC40` | −960 |
| B (2 packets) | −11.6 Hz  | −192  | `00000200` | +512 |

- Difference between senders: SX1262 1536 units (93 Hz), LR1121 1472 units (89 Hz at the SX126x scale): the same
  within one quantization step.
- Both chips report multiples of 64 units (≈3.9 Hz at BW 62.5): the same demodulator design.
- After scaling, LR1121 − SX1262 is constant (+46.6 / +42.6 Hz): the difference of the two receivers' own crystals.
- The register at `0x00F2048C` also follows the sender (tracking state?) but not with this scale.

## Validation (2026-12-08, `getFreqErrorHz()` on the CYD; logs in `docs/fei-data/2026-12-08-validation/`)
| SX1262 | LR1121 (computed) | LR1121 − SX1262 |
|---|---|---|
| −19.4 Hz | +31.0 Hz | +50.4 |
| −112.4 | −58.1 | +54.3 |
| −19.4 | +27.1 | +46.5 |
| −27.1 | +31.0 | +58.1 |
| **+3127.1** (a third, distant sender) | **+3177.5** | +50.4 |
| −11.6 | +27.1 | +38.7 |

Constant +50 ± 6 Hz (the receivers' crystal difference; quantization ±3.9 Hz each) from −112 to +3127 Hz: the
scaling holds to well under 1 %. One outlier (+135.6), the first packet after boot: the probe build read the FEI
only after its slow first register mapping, by when the next sender's packet had started. **The register follows
the latest reception: read it right after `readData()`.**

## Still to confirm
- Other bandwidths / SFs (BW 62.5, SF7 only so far).
- LR1110 / LR1120 (same family; probably the same address).
