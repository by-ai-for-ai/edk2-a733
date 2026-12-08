# A733 Crypto Engine (CE) TRNG — register facts

Clean-room facts for a firmware TRNG driver. Facts (addresses, bit positions,
descriptor layout, method numbers, sequence) were read from the vendor BSP CE
driver (`drivers/ce/`, CE "v5" family, selected for sun60iw2) and the vendor CCU
driver, and checked against live registers on a Radxa Cubie A7A on 2026-12-07.
No vendor code is copied; the firmware driver is written from this file.

## Why

The firmware network stack (`DxeNetLib`) needs an `EFI_RNG_PROTOCOL`, and the
Linux EFI stub seeds its CRNG from it (`efi: RNG=` in the kernel log). The
A733 has no FEAT_RNG (`RNDR`) and the vendor BL31 has no SMCCC TRNG (Linux
registers no `smccc_trng` device). The CE TRNG is the hardware source.

## Block

| Item | Value | Source / check |
|---|---|---|
| CE non-secure base | `0x04603000` (size 0xA0) | DT `ce@4603000` reg[0] |
| CE secure base | `0x04603800` | DT reg[1] — not used |
| IRQ | GIC SPI 168 (NS), 169 (S) | DT — firmware polls, no IRQ |
| Version register `+0x90` | `0x00300201` | **read live on A7A from Linux (NS)** |

## Clocks and reset (main CCU base `0x02002000`)

| Reg | Bits | Meaning | Live value on A7A |
|---|---|---|---|
| CCU+`0x0AC0` | 31 gate, 26:24 mux (0 = 24 MHz, 1 = PLL_PERI0 400M, 2 = PLL_PERI0 600M), 4:0 M | CE module clock | `0x81000000` (on, 400 MHz) |
| CCU+`0x0AC4` | 0 bus gate, 1 CE-sys gate, 16 reset CE (1 = released), 17 reset CE-sys | | `0x00030003` (all on) |
| CCU+`0x05E4` | 2 CE MBUS gate; write with key `0x40302` OR'd into the value | | `0x00000805` (bit 2 on) |

The boot chain leaves the CE clocked and out of reset. A driver should still
set these bits (only OR-ing them in) so it does not depend on that.
**Not exercised on hardware:** the clock-enable write to `0x0AC0` and the keyed
MBUS-gate write to `0x05E4` come from the vendor source only; on every boot so
far the bits were already set, so those writes have never run.
Caution: an earlier read at a hand-typed `0x02001000` returned all zeros —
always use `A733_CCU_BASE` (`0x02002000`).

## CE registers (offsets from the NS base)

| Off | Name | Use |
|---|---|---|
| `0x00` | TSK0 | task descriptor physical address, low 32 bits |
| `0x04` | TSK1 | task descriptor physical address, high bits |
| `0x08` | ICR | interrupt enable, bit *n* = flow *n* |
| `0x0C` | ISR | pending; 2 bits per flow (`0x3 << 2n`), write 1 to clear |
| `0x10` | TLR | task load/start; write `1 << 10` = start a hash/RBG task |
| `0x14` | TSR | task status |
| `0x18` | ERR | error status; 8 bits per flow (`<< 8n`): bit0 unsupported algorithm, bit1 length, bit2 key SRAM, bit5 address |
| `0x90` | VER | version |
| `0xD0` | LPC | bit1 = enable double TRNG entropy source, bit0 = low-power enable. Vendor sets bit1 at init **and after every CE reset**. Live value before any driver: `0`. **Observed 2026-12-07:** a CE reset (CCU+`0x0AC4` bit16 low/high) clears it to `0`; re-setting it and drawing works |

## Task descriptor (hash/RBG task, "new" layout with 5-byte addresses)

Little-endian, no implicit padding, 208 bytes read by hardware:

| Off | Size | Field | TRNG value |
|---|---|---|---|
| 0 | 4 | comm_ctl | bits[7:0] flow id (0); bit12 LPKG (last package) = 1; bit13 DLAV = 0; bit16 IE = 1 |
| 4 | 4 | main_cmd | bits[3:0] hash method = 3 (SHA-256 conditioning); bits[11:8] RNG method = 2 (TRNG) |
| 8 | 5 | data_len | 0 |
| 13 | 5 | key_addr | 0 |
| 18 | 5 | iv_addr | 0 |
| 23 | 1 | pad | 0 |
| 24 | 8 × 20 | scatter[8] | entry: src_addr[5], dst_addr[5], pad[2], src_len u32, dst_len u32 |
| 184 | 5 | next_sg_addr | 0 |
| 189 | 5 | next_task_addr | 0 |
| 194 | 2 | pad | 0 |
| 196 | 12 | reserved | 0 |

For TRNG only `scatter[0].dst_addr` (physical, 40-bit, 5 bytes LE) and
`scatter[0].dst_len` (**bytes**, multiple of 32) are set. Other method numbers:
PRNG = 1 (with SHA-1 = 1 and a 20-byte seed at key_addr), DRBG = 3. The vendor
v5 path does **no** software post-processing of TRNG output (older CE versions
did); conditioning is the SHA-256 selected in main_cmd. Vendor maximum per
request: 8 KiB.

## Sequence (vendor behaviour, restated)

1. Clocks/reset on (above); LPC |= bit1.
2. Build descriptor; make it and the output buffer visible to the device
   (clean descriptor to PoC, invalidate output).
3. ISR = `0x3` (clear flow 0); optionally ICR |= 1.
4. TSK0/TSK1 = descriptor physical address; TLR = `1 << 10`.
5. Wait for ISR flow-0 pending; on timeout read ERR, reset CE (assert/deassert
   CCU+`0x0AC4` bit16), re-set LPC bit1.
6. Invalidate output buffer; read result; clear ISR; ICR back off.
