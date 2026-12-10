# AIC8800D80 over SDIO: host protocol facts

Facts collected for a clean-room UEFI (EDK2) driver. Every statement is in our own words and points at the
place it was taken from as `path:line` (a line range when the fact spans several lines). Nothing here is
vendor code. Only hardware facts are kept: addresses, IDs, field offsets and sizes, byte formats, sequences
and timeouts.

## 0. Sources, build configuration and conventions

| Tag | Path |
|---|---|
| `B/` | `/home/jacob/linux-a733/work/aic8800/src/SDIO/driver_fw/driver/aic8800/aic8800_bsp/` (power-up, SDIO probe, firmware upload) |
| `F/` | `/home/jacob/linux-a733/work/aic8800/src/SDIO/driver_fw/driver/aic8800/aic8800_fdrv/` (FullMAC driver) |
| `FW/` | `/home/jacob/linux-a733/work/aic8800/src/SDIO/driver_fw/fw/aic8800D80/` (firmware shipped with this source tree) |
| `BFW/` | `/mnt/hdd-raid/zero3w-edk2/aic8800d80/` (byte-identical, by md5, to the board's `/usr/lib/firmware/aic8800d80/`) |
| `LOG` | `/home/jacob/openmarket-keys/edk2-a733/research/boards/orangepi-zero3w/v6-boot-no-glasses-2026-12-07.txt` (real Zero 3W boot) |

- The board runs this exact driver tree: the release tag `2026_0123_5f7be68d` is the same in `B/rwnx_version_gen.h:4`
  and `LOG:456`.
- The board's firmware files are not the ones in `FW/`. The patch table, patch, and `fmacfw` md5 sums differ;
  only the adid file matches. Section 2.3 shows why this matters.
- Effective compile flags, taken from the `.cmd` files of the build:
  - BSP: `CONFIG_PLATFORM_UBUNTU` and `CONFIG_AMSDU_RX` are on. There is no `USE_5G`, OOB, `GPIO_WAKEUP`,
    `SDIO_PWRCTRL` or `SDIO_BT` (`B/.aic8800d80_compat.o.cmd`, `B/.aicsdio.o.cmd`).
  - fdrv: `AICWF_RX_REORDER`, `AICWF_ARP_OFFLOAD`, `USE_5G`, `CONFIG_COEX`, `CONFIG_PREALLOC_RX_SKB`,
    `NX_VIRT_DEV_MAX=4`, `NX_REMOTE_STA_MAX=32` (`F/.rwnx_msg_tx.o.cmd`).
  - Every `#ifdef` below has been resolved against these flags.
- **Layout provenance.** Struct offsets and sizes were read with `pahole` from the DWARF in the arm64 objects
  already built in `F/` (`F/rwnx_msg_tx.o`, `F/rwnx_rx.o`, `F/rwnx_msg_rx.o`). They were cross-checked against a
  host gcc build of the same headers with the same defines, and every size agrees.
- All multi-byte fields are little-endian. The message header is written byte-by-byte as LE
  (`B/aic_bsp_driver.h:89-93`, `B/aic_bsp_driver.c:279-286`), and parameter structs are copied raw from LE host memory.
- `bool` fields are 1 byte (`F/lmac_types.h`, no `CONFIG_RWNX_TL4`).
- `mac_addr` is 6 bytes (three u16 words) in over-the-air byte order (`F/lmac_mac.h:43`).

## 1. SDIO transport

### 1.1 Functions, block size, FIFO access
- **Card IDs.** Vendor 0xC8A1 with function-1 device 0x0082 identifies the D80 (`B/aicsdio.c:80,86,266-269`).
  Function 2 has device 0x0182 (`B/aicsdio.c:75`). The board shows both (`LOG:461-462`).
- **Function 1 carries everything.** The BSP lets function 2 trigger its probe, then switches to function 1
  (`B/aicsdio.c:332-348`, `LOG:463`). The fdrv binds only function 1 (`F/aicwf_sdio.c:796`). A second function
  handle is only created for 8801/DC/DW (`B/aicsdio.c:370-372`, `F/aicwf_sdio.c:836-839`). So commands, events
  and data all use function 1, and function 2 is never enabled for the D80.
- **Block size.** Function 1 uses 512-byte blocks (`B/aicsdio.h:20`, set at `B/aicsdio.c:1893` and
  `F/aicwf_sdio.c:3243`).
- **FIFO access.** All bulk I/O is CMD53 to a fixed (non-incrementing) register address: write FIFO 0x10, read FIFO
  0x0F (`B/aicsdio.c:765-802`, `F/aicwf_sdio.c:398-451`, which use Linux `sdio_writesb`/`sdio_readsb`).
- **Transfer lengths.** Host writes are always a whole number of 512-byte blocks (`B/aicsdio.c:932`,
  `F/aicwf_sdio.c:1510`). Read sizes are covered in 1.5.

### 1.2 Function-0 (CCCR) accesses
| CCCR addr | Value | When | Source |
|---|---|---|---|
| 0xF2 (vendor area) | 0x7F | right after enabling F1, in both BSP and fdrv init | `B/aicsdio.c:1906`, `F/aicwf_sdio.c:3256` |
| 0x04 (Int Enable) | 0x07 (master, F1, F2) | bus start | `B/aicsdio.c:1408`, `F/aicwf_sdio.c:2433` |
| 0xF0/0xF1/0xF8 (pad, delay, free-running clock) | not written (`#if 0`) | n/a | `B/aicsdio.c:1912-1945`, `F/aicwf_sdio.c:3262-3295` |

- **The 0xF2 write.** The meaning of 0xF2 = 0x7F is not documented. Linux needs `MMC_QUIRK_LENIENT_FN0` to allow
  the write (`B/aicsdio.c:1891`).
- **The 150 MHz clock is only a log line.** For the D80, `aicbsp_get_feature` reports 150 MHz
  (`B/aic_bsp_driver.h:533`, `B/aic_bsp_driver.c:2225-2239`, `LOG:464`). The code that would apply it in the
  V3 init sits inside `#if 0` (`B/aicsdio.c:1938-1944`, `F/aicwf_sdio.c:3288-3294`). The bus therefore runs
  at whatever clock the host MMC core negotiated. Older chips do apply their clock (`B/aicsdio.c:1818-1824`).

### 1.3 Function-1 vendor registers (V3 map, used by D80)
Register map: `F/aicwf_sdio.h:34-46` and `B/aicsdio.h:36-48`. The role mapping for D80 is at
`B/aicsdio.c:1765-1777` and `F/aicwf_sdio.c:3090-3103`. The driver's generic field names `sleep_reg` and
`wakeup_reg` point to 0x01 and 0x02 on this chip.

| Addr | Vendor name | Use (CMD52 unless noted) | Source |
|---|---|---|---|
| 0x00 | INTR_ENABLE | write 0x07 at bus start; write 0x00 on release | `B/aicsdio.c:1414,1723`, `F/aicwf_sdio.c:2442` |
| 0x01 | INTR_PENDING | bit 4 (0x10) reads 1 when the device is awake/ready; bit 0 is the device-to-host soft-interrupt flag, cleared by the host with a read-modify-write | `F/aicwf_sdio.c:3311-3323,2935-2946`, `B/aicsdio.c:835-837` |
| 0x02 | INTR_TO_DEVICE | host-to-device doorbell. 0x11 = wake request (fdrv init); 0x02 = written on command timeout; 0x04 = written after firmware start, but only in GPIO_WAKEUP/PWRCTRL builds (not this one) | `F/aicwf_sdio.c:3305`, `F/rwnx_cmds.c:261,385`, `B/aic_bsp_driver.c:2019-2024` |
| 0x03 | FLOW_CTRL_Q1 | number of free firmware RX buffers (TX credits), each 1536 bytes; read raw, with no mask, on the D80 | `B/aicsdio.h:54`, `B/aicsdio.c:723-731` |
| 0x04 | MISC_INT_STATUS | first read on every interrupt; says what and how much to read (1.5) | `F/aicwf_sdio.c:2927-2934` |
| 0x05 | BYTEMODE_LEN | byte-mode read length in 32-bit words | `F/aicwf_sdio.c:1743-1758` |
| 0x06 | BYTEMODE_LEN_MSB | defined, never used | `F/aicwf_sdio.h:40` |
| 0x07 | BYTEMODE_ENABLE | written 0x01 at init ("1 = no byte mode") | `B/aicsdio.c:1949`, `F/aicwf_sdio.c:3299` |
| 0x08 / 0x09 / 0x0A | MISC_CTRL / FLOW_CTRL_Q2 / CLK_TEST_RESULT | defined, never used | `F/aicwf_sdio.h:42-44` |
| 0x0F | RD_FIFO | CMD53 read port | `F/aicwf_sdio.h:45` |
| 0x10 | WR_FIFO | CMD53 write port | `F/aicwf_sdio.h:46` |

- **Sleep/wake handshake.** The runtime handshake (write 0x10 to reg 0x01 to allow sleep; write 0x11 to reg 0x02,
  then poll reg 0x01 bit 4 up to 10 times at 200 µs, retried 20 times at 100 µs) is compiled only with
  `CONFIG_SDIO_PWRCTRL` (`B/aicsdio.c:805-916`). It is not in this build, so the host never lets the device sleep.

### 1.4 Host-to-chip framing
Every unit starts with a 4-byte SDIO header:

| Byte | Meaning | Source |
|---|---|---|
| 0 | length, bits 7:0 | `B/aic_bsp_driver.c:264`, `F/aicwf_sdio.c:2273` |
| 1 | length, bits 11:8 (upper nibble zero) | `B/aic_bsp_driver.c:265`, `F/aicwf_sdio.c:2274` |
| 2 | type: 0x11 = command message, 0x01 = data frame | `B/aic_bsp_driver.c:266`, `F/aicwf_sdio.c:2275` |
| 3 | CRC-8 of bytes 0..2 (the D80 family; older chips put 0 here) | `B/aic_bsp_driver.c:267-274`, `F/aicwf_sdio.c:2276-2284` |

- **Length.** The length field counts the bytes after the 4-byte header.
- **CRC.** Polynomial 0x07, MSB first, init 0, no reflection, no final XOR (= CRC-8/SMBUS; the check value for
  "123456789" is 0xF4). The vendor's bit loop is at `B/aicsdio.c:2090-2112` and `F/aicwf_sdio.c:3450`. We
  confirmed that it matches the standard algorithm on 100 000 random 3-byte inputs. Example: length 0x414 with
  type 0x11 gives CRC 0x2A.

**Command write (one message per transfer).**
- Layout: header, then 4 zero bytes (the "dummy word"), then the 8-byte message header (3.1), then the
  parameters (`B/aic_bsp_driver.c:256-291`, `F/rwnx_cmds.c:549-595`).
- Padding:
  1. Zero-pad to a multiple of 4.
  2. If the result is not a multiple of 512, append 4 more zero bytes (the "tail").
  3. Transfer `(len_with_tail / 512 + 1) * 512` bytes (`B/aicsdio.c:1023-1037`, `F/aicwf_sdio.c:1863-1877`).
- The command buffer is 1536 bytes (`B/aicsdio_txrxif.h:16`, `F/aicwf_txrxif.h:22`).
- Example: a 1 KiB memory-block write is 4+4+8+1032 = 1048 bytes, which goes out as 1536 bytes (3 blocks).
- **Message flow control.**
  - The BSP waits until reg 0x03 > 0 and the transfer length is below `credits * 1536`, retrying up to 10
    times (`B/aicsdio.c:1039-1061`).
  - The fdrv skips this check (`#if 0` at `F/aicwf_sdio.c:1878-1888`).
  - Each credit-poll loop reads reg 0x03 up to 50 times: about 29 reads with 200 µs gaps, then 10 reads with
    1 ms (BSP) or 2 ms (fdrv) gaps, then 10 ms gaps (`B/aicsdio.c:722-748`, `F/aicwf_sdio.c:362-392`).

**Data write (aggregated).**
- Each sub-frame is a header (type 0x01), then the 28-byte `hostdesc` (4.1), then the payload, zero-padded to
  4 bytes. Sub-frames are packed back to back (`F/aicwf_sdio.c:2263-2316`).
- After the last sub-frame, a 4-byte zero tail is added if the total is not a multiple of 512, and the transfer
  is rounded up to 512 (`F/aicwf_sdio.c:2354-2372,1508-1512`).
- Limits:
  - at most `tx_aggr_counter` = 32 frames per aggregate (`F/aicwf_sdio.c:64`);
  - a 1536×64-byte aggregate buffer (`F/aicwf_txrxif.h:24`);
  - data is only sent while reg 0x03 > `DATA_FLOW_CTRL_THRESH` (2), and an aggregate holds at most
    `credits - 2` frames (`F/aicwf_sdio.h:59`, `F/aicwf_sdio.c:373,1978-2001,2144-2149`).
- The host subtracts the number of frames it sent from its cached credit count (`F/aicwf_sdio.c:2147,2190`).
- A pending command always goes before queued data (`F/aicwf_sdio.c:1946-1963,1990-1999`).

### 1.5 Chip-to-host
- **Notification.** Linux uses the SDIO card interrupt (`B/aicsdio.c:1406`, `F/aicwf_sdio.c:2425`).
- **Interrupt handler for the D80** (`F/aicwf_sdio.c:2923-2987`; the BSP copy is at `B/aicsdio.c:1545-1600`):
  1. Read reg 0x04 into `s`. A read error aborts.
  2. If bit 7 of `s` is set ("other interrupt"), read reg 0x01, clear bit 0 and write it back.
  3. Let `m = s | 0x08`.
     - If `m <= 120` ("function 1" branch): `s == 120` means byte mode (read reg 0x05 = n, then read n×4 bytes).
       Otherwise read `(s & 0x7F) * 512` bytes.
     - If `m > 120` ("function 2" branch): `m == 127` means byte mode. Otherwise read `(s & 0x07) * 512` bytes.
  4. `s == 0` means nothing to read.
  5. All reads use F1 address 0x0F. The BSP's "function 2" branch would use a function handle that is NULL on
     the D80 (`B/aicsdio.c:785-793,1569-1580`).
- **One read per interrupt.** The D80 handler performs a single read per interrupt; older chips loop on their
  status register (`F/aicwf_sdio.c:2890-2921`).
- **Polling is tolerated.** In the OOB build, a thread calls the same handler every 1000 ms even without an event
  (`F/aicwf_sdio.c:2491,2533-2551`). Reading reg 0x04 unprompted is therefore normal vendor behaviour.

**Read-buffer parsing** (`F/aicwf_txrxif.c:284-448`, `B/aicsdio_txrxif.c:149-234`):
- One read can hold several packets. Each starts 4-byte aligned; parsing stops at a zero 16-bit length or at the
  end of the buffer (`F/aicwf_txrxif.c:246-263`).

| Offset | Field |
|---|---|
| 0..1 | `len` (LE16) |
| 2 | type. Bit 4 clear = data frame. Bit 4 set = config, with `type & 0x7F`: 0x11 = message (confirm or indication), 0x12 = TX confirm, 0x13 = firmware log text (`F/aicwf_sdio.h:75-81`, `F/aicwf_txrxif.c:352-359`) |
| 3 | not checked by the host (for data frames it is part of `hw_rxhdr`, see 4.2) |

- **Data packet.** It occupies `len + 60` bytes. The next packet starts at `roundup(len + 60, 4)`
  (`F/aicwf_txrxif.h:28`, `F/aicwf_txrxif.c:316-334`).
- **Config packet.** The payload starts at offset 4. The next packet starts at `4 + roundup(len, 4)`
  (`F/aicwf_txrxif.c:335-363`).

## 2. Bring-up, from power-on to a running FullMAC

### 2.1 Power and reset
- **No power sequencing in this build.** With `PLATFORM_UBUNTU`, the driver registers a placeholder SDIO driver
  and waits up to 2000 ms for the card to enumerate (`B/aicsdio.c:574-596`). It then waits up to another
  2000 ms for its real probe (`B/aicsdio.c:645-660`).
- **The Allwinner variant** (not built) switches WLAN power off for 50 ms, on for 50 ms, then rescans the MMC bus
  (`B/aicsdio.c:581-586`). Power-off holds for 100 ms (`B/aicsdio.c:625-626`).
- **The GPIO itself is board data.** Which pin controls WLAN power is not in this source (see 6).

### 2.2 Sequence
| # | Step | Details | Source |
|---|---|---|---|
| 1 | F1 init (BSP) | set block size 512, enable F1, CCCR 0xF2 = 0x7F, F1 reg 0x07 = 0x01 | `B/aicsdio.c:1877-1956` |
| 2 | Bus start (BSP) | CCCR 0x04 = 0x07, F1 reg 0x00 = 0x07 | `B/aicsdio.c:1401-1417` |
| 3 | Chip revision | `DBG_MEM_READ` of 0x40500000: rev = `(data >> 16) & 0x3F`; "H" part if `((data >> 16) & 0xC0) == 0xC0`. rev 1 selects the `_u01` set; rev 3 (U02) or 7 (U03) selects `_u02`; H selects `fmacfw_8800d80_h_u02.bin` | `B/aic_bsp_driver.c:2140-2156`, `B/aic_bsp_driver.h:482-487`, `B/aic_bsp_main.c:149-200` |
| 4 | System config | the D80 table is empty, so nothing is written | `B/aic8800d80_compat.c:26-41` |
| 5 | Patch chain (adid, patch, table) | always runs for the D80 (`btenable = 1`); see 2.3 | `B/aic_bsp_driver.c:2147,2203-2210,1685-1709` |
| 6 | Wi-Fi firmware | `fmacfw_8800d80_u02.bin` written to 0x00120000 (`RAM_FMAC_FW_ADDR`) in 1 KiB chunks | `B/aic_bsp_driver.h:345`, `B/aic_bsp_driver.c:1982-1986` |
| 7 | Runtime config patch | see 2.4 | `B/aic8800d80_compat.c:154-290` |
| 8 | Start | `DBG_START_APP_REQ` {bootaddr 0x00120000, boottype 1 = `HOST_START_APP_AUTO`}, wait for `DBG_START_APP_CFM`; `bootstatus & 0xFF` is kept as hwinfo | `B/aic_bsp_driver.c:1711-1727`, `B/aic_bsp_driver.h:245-250` |
| 9 | BSP hands over | the BSP marks its bus down and releases the SDIO IRQ | `B/aicsdio.c:203-204,667-678` |
| 10 | F1 re-init (fdrv) | as step 1, then reg 0x02 = 0x11, wait 5 ms, read reg 0x01 and expect bit 4 set ("sdio ready"; a missing bit is only logged) | `F/aicwf_sdio.c:3226-3326` |
| 11 | Bus start (fdrv) | CCCR 0x04 = 0x07, F1 reg 0x00 = 0x07 | `F/aicwf_sdio.c:2413-2449` |
| 12 | FullMAC config | message sequence in 2.6 | `F/rwnx_main.c:5976-6195` |

- **No extra wait after the start command.** Besides the 5 ms in step 10, there is no delay between
  `DBG_START_APP_CFM` and the first fdrv message (`F/rwnx_main.c:6416-6450`, `F/aicwf_sdio.c:1265-1274,856-864`).
- **Not used here:** `lmacfw_rf_8800d80_u02.bin` is only for RF test mode (testmode 1) (`B/aic_bsp_main.c:165-171`).

**Memory-write commands used for all uploads**
- `DBG_MEM_BLOCK_WRITE_REQ` parameters: `memaddr` u32 at offset 0, `memsize` u32 at 4, then 1024 data bytes at 8.
  `param_len` is always the full struct size, 1032, even when `memsize` is smaller
  (`B/aic_bsp_driver.h:253-257`, `B/aic_bsp_driver.c:367-385`).
- Files are cut into 1024-byte chunks at `addr + i`; the last chunk carries the remainder
  (`B/aic_bsp_driver.c:1272-1320`).
- `DBG_MEM_WRITE_REQ` is {addr, data} and `DBG_MEM_MASK_WRITE_REQ` is {addr, mask, data}. Every one of these
  commands waits for its confirm (`B/aic_bsp_driver.c:406-442`).

### 2.3 Patch-table chain (BT/ROM patch files)
- **File format** (`B/aic_bsp_driver.c:1336-1399`):
  - a 16-byte tag `"AICBT_PT_TAG"`, zero-padded;
  - then entries, each { name[16], type u32, len u32, `len` pairs of {addr u32, value u32} };
  - an entry with type ≥ 1000 is treated as having no data.
- **Entry types** (`B/aic_bsp_driver.h:430-438`): 0 PINF (info), 1 TRAP, 2 PATCH_TB4, 3 MODE, 4 POWER_ON,
  5 PATCH_TAF, 6 VER (ASCII text).
- **PINF interpretation** (`B/aic_bsp_driver.c:1400-1443`). The pairs fill these fields in order:
  1. adid_addrinf, addr_adid
  2. patch_addrinf, addr_patch
  3. reset_addr, reset_val
  4. adid_flag_addr, adid_flag
  5. ext_patch_nb_addr, ext_patch_nb (only read if PINF has more than 4 pairs)
  6. after that: ext_patch_nb pairs of {id, addr}.

  The entry's length is then cut to 4 pairs before the replay step. These values override the defaults compiled
  into the driver for D80 U02 (adid 0x00201940, patch 0x0020B43C: `B/aic_bsp_driver.h:360-361`,
  `B/aic_bsp_driver.c:1536-1540`).

**What the host does, in order** (`B/aic_bsp_driver.c:1561-1566,1632-1682`):
1. Upload `fw_adid_8800d80_u02.bin` to `addr_adid`.
2. Upload `fw_patch_8800d80_u02.bin` to `addr_patch`.
3. For each ext patch, upload `fw_patch_8800d80_u02_ext<id>.bin` to its address. The D80 does no pre-writes
   here; other variants do (`B/aic_bsp_driver.c:1445-1488`).
4. Replay every entry except VER as one `DBG_MEM_WRITE_REQ` per pair. For the MODE entry, the host first
   overwrites the values of pairs 0..8 with:
   - hwinfo<0 → 1, and hwinfo → 0xFFFFFFFF;
   - cpmode 0;
   - btmode 5 (BT_ONLY_COANT);
   - btport 2 (UART);
   - uart_baud 1500000;
   - flow control 1;
   - lpm 0;
   - txpwr_lvl 0x6F2F.

   After the POWER_ON entry, wait 100 ms (`B/aic_bsp_driver.c:1643-1674,1596-1603`, `B/aic_bsp_driver.h:513-529`).
   `LOG:474-479` shows these values on the board.

**Decoded tables** (decoded with a short script that follows the format above):

| | Board (`BFW/`, VER "Jul 11 2024 … 73d2ce5") | Tree (`FW/`, VER "Aug 01 2025 … a26f071") |
|---|---|---|
| PINF pairs | 4 | 6 |
| adid_addrinf → addr_adid | [0x001E602C] = 0x00201940 | [0x001E7E9C] = 0x00201940 |
| patch_addrinf → addr_patch | [0x001E6030] = 0x001E0000 | [0x001E7EA0] = 0x001E0000 |
| reset / adid flag pairs | [0x40500150] = 1, twice | same |
| ext patches | none | 1: id 0 → 0x0020B43C (`fw_patch_8800d80_u02_ext0.bin`, 16136 bytes) |
| TRAP / TB4 / MODE / POWER_ON / TAF pairs | 2793 / 48 / 9 / 3 / 23 | 27 / 57 / 18 / 3 / 31 |
| POWER_ON pairs (both) | [0x40500128]=0x80, [0x4050004C]=0x00080000, [0x4050012C]=0x80 | same |

- **Do not hard-code this chain.** The upload addresses and the presence of an ext file come from the table, so
  a driver must parse PINF at runtime.
- **Cost on the board:** about 2,900 round-trip memory writes, roughly 0.6 s (`LOG:472-479`). Uploading
  `fmacfw` (341212 bytes) takes about 0.12 s once the file is read (`LOG:481-483`).

### 2.4 Runtime config patch after the firmware image is written
All reads are `DBG_MEM_READ_REQ` and all writes are `DBG_MEM_WRITE_REQ` (`B/aic8800d80_compat.c:154-290`):
1. **Read the firmware's pointers.**
   - `config_base` = word at 0x00120198.
   - `patch_str` = word at 0x001201A0.
   - `ver` = word at 0x0012001C. Both images hold 0x06090101, which matches `LOG:483`.
   - If `ver > 0x06090100`: `start` = word at 0x001201A4. Otherwise `start` = 0x0016F800.
   - In the board image these words read `config_base` 0x001730DC, `patch_str` 0x00174000 and `start` 0x0017CD7C
     (file offsets 0x198, 0x1A0, 0x1A4).
2. **Write the patch header at `patch_str`** (layout `B/aic8800d80_compat.c:9-21`):
   - +0 = 0x48435450 (`"PTCH"`);
   - +8 = 0x50544348 (`"HCTP"`);
   - +4 = `start`;
   - +12 = pair count.
3. **Write the pairs at `start + 8*i`:** {`config_base` + offset, value}. With this build's flags they are
   (`B/aic8800d80_compat.c:72-121`; confirmed by dumping the 24-byte `patch_tbl_8800d80` from `.data` of the
   built `B/aic8800d80_compat.o`):
   - {0x00B4, 0xF3010000}: there is no `USE_5G` in the BSP;
   - {0x0170, 0x0100000A}: from `AMSDU_RX`;
   - {0x0188, 0x00000001}: `user_ext_flags` = power-offset-overrides-calibration.
4. **Clear the block table:** write 0 to `patch_str` +48, +52, +56 and +60 (`block_size[0..3]`).

Step 7's GPIO/OOB table is only built with `CONFIG_OOB`, so nothing is written for it (`B/aic8800d80_compat.c:123-150`).

### 2.5 `aic_userconfig_8800d80.txt`
- **Host-side only.** The file is parsed on the host and never uploaded. If it is missing, defaults are used and
  bring-up continues (`F/aicwf_compat_8800d80.c:56-82`, `F/rwnx_platform.c:3261-3288`).
- **Syntax** (`F/rwnx_platform.c:1743-1806`): `key=value` lines. `#` starts a comment. Only digits and `-` are
  kept from the value.
- **Keys that matter for the D80** (`F/rwnx_platform.c:1410-1680`):
  - `enable` and `lvl_*_2g4/_5g` (the per-rate power table, v3);
  - `lvl_adj_enable`, `lvl_adj_*` (:1571);
  - `loss_enable_2g4/5g`, `loss_value_*` (:1591-1597);
  - `ofst_enable`, `ofst_*` (:1599);
  - `xtal_enable`, `xtal_cap`, `xtal_cap_fine` (:1670-1675).
- **Where the values go:** into `MM_SET_TXPWR_IDX_LVL_REQ`, `MM_SET_TXPWR_LVL_ADJ_REQ`, `MM_SET_TXPWR_OFST_REQ`
  and the xtal fields of `MM_SET_RF_CALIB_REQ` (2.6).
- **Compiled-in defaults:** power-table v3 enabled, 20/18/16 dBm-class levels; offsets and adj disabled; xtal
  disabled (`F/rwnx_platform.c:67-206`).
- The board's copy differs from `FW/`'s. The board logs two keys it does not recognise (`LOG:491-492`).

### 2.6 FullMAC configuration messages (fdrv, in order)
| # | Message | Parameters sent | Source |
|---|---|---|---|
| 1 | `DBG_MEM_READ` ×2 | 0x40500000 (chip id = data>>16) and 0x00000020 (sub-id = low byte) | `F/rwnx_main.c:5572-5592` |
| 2 | `MM_SET_STACK_START_REQ` | is_stack_start 1, efuse_valid 0, set_vendor_info 0x20, fwtrace_redir 0. CFM gives {is_5g_support, vendor_info} | `F/rwnx_main.c:5995-6004`, `F/rwnx_msg_tx.c:1400-1421` |
| 3 | `MM_GET_FW_VERSION_REQ` | 1 zero byte. CFM gives {len u8, ASCII[63]} | `F/rwnx_main.c:6006-6008`, `F/rwnx_msg_tx.c:2189-2205` |
| 4 | `MM_SET_TXPWR_IDX_LVL_REQ` | 95-byte union; the first 69 bytes hold the v3 table (enable, then signed dBm levels: 12 for 11b/g, 10 HT/VHT, 12 HE at 2.4 GHz, 12 11a, 10 VHT, 12 HE at 5 GHz). Sent only if enable ≠ 0 | `F/aicwf_compat_8800d80.c:29`, `F/rwnx_msg_tx.c:2290-2424`, `F/lmac_msg.h:1321-1330` |
| 5 | `MM_SET_TXPWR_OFST_REQ` | 86-byte union; sent only if `ofst_enable` (default off) | `F/rwnx_msg_tx.c:2690-2751` |
| 6 | `MM_SET_TXPWR_LVL_ADJ_REQ` | 10 bytes; sent only if `lvl_adj_enable` (default off) | `F/rwnx_msg_tx.c:2559-2603` |
| 7 | `MM_SET_RF_CALIB_REQ` | cal_cfg_24g 0x0F8F, cal_cfg_5g 0x0F0F, param_alpha 0x0C34C008, bt_calib_en 0, bt_calib_param 0x264203, xtal_cap/xtal_cap_fine (0/0 unless `xtal_enable`). CFM gives 4 gain-table addresses | `F/rwnx_msg_tx.c:1293-1335` |
| 8 | `MM_GET_MAC_ADDR_REQ` | get = 1. CFM gives mac[6] from efuse. If bytes 0..3 are all zero the driver uses 88:00:33:77 plus 2 random bytes | `F/rwnx_main.c:6116-6131,5847,5865`, `F/rwnx_msg_tx.c:1341-1362` |
| 9 | `MM_RESET_REQ` | none | `F/rwnx_main.c:6134` |
| 10 | `MM_VERSION_REQ` | none. CFM is `mm_version_cfm` (3.3) | `F/rwnx_main.c:6142` |
| 11 | `ME_CONFIG_REQ` | capabilities and power save (3.3) | `F/rwnx_main.c:6159-6167` |
| 12 | `ME_CHAN_CONFIG_REQ` | allowed channel list (3.3) | `F/rwnx_main.c:6187-6195` |
| 13 | `MM_START_REQ` (first interface up) | phy_cfg 64 zero bytes, uapsd_timeout 300, lp_clk_accuracy 20 | `F/rwnx_main.c:1080-1084`, `F/rwnx_msg_tx.c:473-492`, `F/rwnx_mod_params.c:44,64,1648` |
| 14 | `MM_SET_COEX_REQ` | bt_on 1, disable_coexnull 0, enable_nullcts 1, periodic 0, timeslot_set 0 | `F/rwnx_main.c:1093-1097`, `F/rwnx_msg_tx.c:971-996` |
| 15 | `MM_ADD_IF_REQ` | type `MM_STA` (0), addr = MAC, p2p 0. CFM gives {status, inst_nbr}; inst_nbr is the vif index used everywhere after | `F/rwnx_main.c:1153-1168`, `F/rwnx_msg_tx.c:508-562` |

- **phy_cfg is all zeros.** The routine that would fill it is `#if 0` (`F/rwnx_mod_params.c:1648`).

**Timeouts**
- BSP confirm wait: 6000 ms × queue depth (`B/aic_bsp_driver.h:19`, `B/aic_bsp_driver.c:119-131`).
- BSP command send: 5000 ms (`B/aicsdio_txrxif.h:19`, `B/aicsdio.c:1196-1200`).
- fdrv confirm wait: 6000 ms × queue depth (`F/rwnx_cmds.h:27`, `F/rwnx_cmds.c:257`).
- fdrv probe-to-ready: 9000 ms (`F/rwnx_main.c:6401,6434`).

## 3. Message (command) interface

### 3.1 Header and matching
| Frame offset | Host → chip (A2E) | Chip → host (E2A) |
|---|---|---|
| 0..3 | SDIO header (type 0x11) | SDIO header (type 0x11) |
| 4..5 | 0 (dummy word) | message id |
| 6..7 | 0 (dummy word) | dest id (ignored) |
| 8..9 | message id | src id (ignored) |
| 10..11 | destination task | param_len |
| 12..13 | source task = 100 (`DRV_TASK_ID`) | pattern (u32, 12..15) |
| 14..15 | param_len | (pattern) |
| 16.. | parameters | parameters |

Sources: `B/aic_bsp_driver.c:256-291`, `F/rwnx_cmds.c:549-595`, `F/ipc_shared.h:505-512`, `F/lmac_msg.h:112`.

- **Parameters start at offset 16 in both directions.** The A2E SDIO length field covers bytes 4..end, i.e.
  `12 + param_len`.
- **The E2A pattern field is not checked.** The constant 0xADDEDE2A is defined (`F/ipc_shared.h:103`), but the
  SDIO path never compares against it.
- **Message ID** = `(task << 10) | index` (`F/lmac_msg.h:123`; `B/aic_bsp_driver.h:176-179`).
- **Task numbers** (`F/lmac_msg.h:32-70`): MM 0, DBG 1, SCAN 2, TDLS 3, SCANU 4, ME 5, SM 6, APM 7, BAM 8,
  MESH 9, RXU 10, RM 11, TWT 12, API 13. The request's destination task is the task field of its ID.
- **Confirms are matched by message ID only.** Each pending command records the confirm ID it expects. An
  incoming message with that ID completes the command, and its parameters are copied into the caller's buffer.
  Any other message goes to an indication handler chosen by (task, index) (`F/rwnx_cmds.c:432-480`,
  `F/rwnx_msg_rx.c:1501-1588`; BSP: `B/aic_bsp_driver.c:157-195`).
- **One command in flight.** There is no token on the wire. The fdrv waits for its queue to drain before sending
  a command that expects a reply (`F/rwnx_cmds.c:142-162`).
- **Gotchas.**
  - `rwnx_send_msg` returns 0 even when the confirm timed out (`F/rwnx_msg_tx.c:405`). A failure only shows up as
    a zeroed confirm buffer.
  - On timeout the host writes 0x02 to reg 0x02 and treats the command manager as crashed
    (`F/rwnx_cmds.c:257-276`).

### 3.2 Message IDs (values computed from `F/lmac_msg.h`)
| Name | ID | Line | Name | ID | Line |
|---|---|---|---|---|---|
| MM_RESET_REQ/CFM | 0x0000/0x0001 | 140 | DBG_MEM_READ_REQ/CFM | 0x0400/0x0401 | 3003 |
| MM_START_REQ/CFM | 0x0002/0x0003 | 144 | DBG_MEM_WRITE_REQ/CFM | 0x0402/0x0403 | 3007 |
| MM_VERSION_REQ/CFM | 0x0004/0x0005 | 148 | DBG_ERROR_IND | 0x0408 | 3019 |
| MM_ADD_IF_REQ/CFM | 0x0006/0x0007 | 152 | DBG_MEM_BLOCK_WRITE_REQ/CFM | 0x040B/0x040C | 3025 |
| MM_REMOVE_IF_REQ/CFM | 0x0008/0x0009 | 156 | DBG_START_APP_REQ/CFM | 0x040D/0x040E | 3029 |
| MM_KEY_ADD_REQ/CFM | 0x0024/0x0025 | 212 | DBG_MEM_MASK_WRITE_REQ/CFM | 0x0411/0x0412 | 3037 |
| MM_KEY_DEL_REQ/CFM | 0x0026/0x0027 | 216 | SCANU_START_REQ | 0x1000 | 1683 |
| MM_CONNECTION_LOSS_IND | 0x0043 | 277 | SCANU_START_CFM (scan finished) | 0x1001 | 1685 |
| MM_SET_COEX_REQ/CFM | 0x0065/0x0066 | 341 | SCANU_RESULT_IND | 0x1004 | 1691 |
| MM_SET_RF_CALIB_REQ/CFM | 0x0069/0x006A | 345 | SCANU_VENDOR_IE_REQ/CFM | 0x1007/0x1008 | 1697 |
| MM_GET_MAC_ADDR_REQ/CFM | 0x0073/0x0074 | 365 | SCANU_START_CFM_ADDTIONAL | 0x1009 | 1699 |
| MM_SET_TXPWR_IDX_LVL_REQ/CFM | 0x0077/0x0078 | 371 | SCANU_CANCEL_REQ/CFM | 0x100A/0x100B | 1700 |
| MM_SET_TXPWR_OFST_REQ/CFM | 0x0079/0x007A | 374 | ME_CONFIG_REQ/CFM | 0x1400/0x1401 | 1793 |
| MM_SET_STACK_START_REQ/CFM | 0x007B/0x007C | 377 | ME_CHAN_CONFIG_REQ/CFM | 0x1402/0x1403 | 1797 |
| MM_GET_FW_VERSION_REQ/CFM | 0x0080/0x0081 | 385 | ME_SET_CONTROL_PORT_REQ/CFM | 0x1404/0x1405 | 1801 |
| MM_SET_TXPWR_LVL_ADJ_REQ/CFM | 0x0089/0x008A | 399 | ME_TKIP_MIC_FAILURE_IND | 0x1406 | 1805 |
| MM_FW_PANIC_IND / MM_FW_ASSERT_IND | 0x0095/0x0096 | 417 | ME_TX_CREDITS_UPDATE_IND | 0x140B | 1815 |
| SM_CONNECT_REQ/CFM | 0x1800/0x1801 | 2456 | SM_DISCONNECT_REQ/CFM | 0x1803/0x1804 | 2462 |
| SM_CONNECT_IND | 0x1802 | 2460 | SM_DISCONNECT_IND | 0x1805 | 2466 |
| SM_EXTERNAL_AUTH_REQUIRED_IND | 0x1806 | 2468 | | | |

### 3.3 Parameter layouts (offset: field, size in bytes; `param_len` = total size)
**Firmware and version information**
- **`mm_version_cfm`** (28 bytes, `F/lmac_msg.h:732`): 0 version_lmac 4, 4 version_machw_1 4,
  8 version_machw_2 4, 12 version_phy_1 4, 16 version_phy_2 4, 20 features 4, 24 max_sta_nb 2, 26 max_vif_nb 1.
- **`mm_get_fw_version_cfm`** (64 bytes, `:2217`): 0 len 1, 1 text 63.
- **`mm_set_stack_start_req`** (4 bytes, `:1491`): is_stack_start, efuse_valid, set_vendor_info, fwtrace_redir
  (1 byte each). **CFM** (`:1498`): 0 is_5g_support, 1 vendor_info.

**MAC address and calibration**
- **`mm_get_mac_addr_req`** (4 bytes, `:1271`): 0 get u32. **CFM** (`:1275`): 0 mac[6].
- **`mm_set_rf_calib_req`** (24 bytes, `:1231`): 0 cal_cfg_24g 4, 4 cal_cfg_5g 4, 8 param_alpha 4,
  12 bt_calib_en 4, 16 bt_calib_param 4, 20 xtal_cap 1, 21 xtal_cap_fine 1.
  **CFM** (16 bytes, `:1255`): rxgain_24g, rxgain_5g, txgain_24g, txgain_5g addresses (u32 each).

**Start and interfaces**
- **`mm_start_req`** (72 bytes, `:560`): 0 phy_cfg 64 (16 u32), 64 uapsd_timeout 4, 68 lp_clk_accuracy 2.
- **`mm_add_if_req`** (10 bytes, `:642`): 0 type 1 (MM_STA 0, IBSS 1, AP 2, MESH 3, MONITOR 4, `:425-437`),
  2 addr 6, 8 p2p 1. **CFM** (`:718`): 0 status, 1 inst_nbr. **`mm_remove_if_req`** (`:726`): 0 inst_nbr.
- **`mm_set_coex_req`** (16 bytes, `:1190`): 0 bt_on, 1 disable_coexnull, 2 enable_nullcts,
  3 enable_periodic_timer, 4 coex_timeslot_set, 8 coex_timeslot[2] (u32).

**Regulatory**
- **`mac_chan_def`** (6 bytes, `F/lmac_mac.h:109`): 0 freq u16 (MHz), 2 band u8 (0 = 2.4 GHz, 1 = 5 GHz),
  3 flags u8 (`CHAN_NO_IR` 1, `CHAN_DISABLED` 2, `CHAN_RADAR` 4: `F/lmac_mac.h:101-105`), 4 tx_power s8 (dBm, capped at 127).
- **`me_chan_config_req`** (254 bytes, `:1871`): 0 chan2G4[14] (mac_chan_def), 84 chan5G[28], 252 chan2G4_cnt,
  253 chan5G_cnt.
- This build only ever sets `CHAN_DISABLED`; NO_IR and RADAR need `CONFIG_RADAR_OR_IR_DETECT`
  (`F/rwnx_msg_tx.c:125-139,3121-3171`).
- The default country is "00" (`F/rwnx_mod_params.c:235-237`).
- No `MM_SET_CHANNEL_REQ` is sent for the primary chain in FullMAC (`F/rwnx_msg_tx.c:603-608`). Channels travel
  inside the scan and connect requests.

**`me_config_req`** (112 bytes, `:1843`)
| Offset | Field | Size | Notes |
|---|---|---|---|
| 0 | ht_cap | 32 | ht_capa_info u16 @0, a_mpdu_param @2, mcs_rate[16] @3, ht_extended_capa u16 @20, tx_beamforming_capa u32 @24, asel_capa @28 |
| 32 | vht_cap | 12 | vht_capa_info u32 @0, rx_mcs_map @4, rx_highest @6, tx_mcs_map @8, tx_highest @10 |
| 44 | he_cap | 56 | mac_cap_info[6] @0, phy_cap_info[11] @6, mcs_supp (6×u16) @18, ppe_thres[25] @30 |
| 100 | tx_lft | 2 | 1000 ms (`F/rwnx_tx.h:31`) |
| 102 | phy_bw_max | 1 | forced to 2 (80 MHz) for the D80 (`F/rwnx_msg_tx.c:2981-2986,3074-3079`) |
| 103..109 | ht_supp, vht_supp, he_supp, he_ul_on, ps_on, ant_div_on, dpsm | 1 each | defaults: he_ul_on 0, ps_on 1, ant_div 1, dpsm 0 (`F/rwnx_mod_params.c:39,65,74,90`) |

The HT/VHT/HE values themselves come from the Linux band definitions after module-parameter adjustment
(`F/rwnx_main.c:340-365`, `F/rwnx_mod_params.c:694-1200`).

**Scan**
- **`scanu_start_req`** (376 bytes, `:1711`): 0 chan[42] (mac_chan_def, 252), 252 ssid[3] (each {len u8,
  bytes[32]} = 33), 352 bssid 6, 360 add_ies u32, 364 add_ie_len u16, 366 vif_idx, 367 chan_cnt, 368 ssid_cnt,
  369 no_cck, 372 duration u32.
- **Values the vendor sends:** bssid = ff:ff:ff:ff:ff:ff; add_ies 0; add_ie_len 0; duration 0
  (`F/rwnx_msg_tx.c:3885-3986`).
- **Extra probe-request IEs** go first in `SCANU_VENDOR_IE_REQ` (260 bytes, `:1735`: 0 add_ie_len u16,
  2 vif_idx, 3 ie[256]), sent before the scan (`F/rwnx_msg_tx.c:3951-3965`).
- **Scan sequence.**
  1. Send `SCANU_START_REQ`.
  2. The command completes on `SCANU_START_CFM_ADDTIONAL` (0x1009) (`F/rwnx_msg_tx.c:3989`).
  3. Each BSS arrives as a `SCANU_RESULT_IND`.
  4. `SCANU_START_CFM` (0x1001, {vif_idx, status, result_cnt}, `:1742`) arrives later as an indication and means
     the scan is finished (`F/rwnx_msg_rx.c:668-709`).
- Cancel with `SCANU_CANCEL_REQ` (`param_len` 0) → `SCANU_CANCEL_CFM` {status}.
- **`scanu_result_ind`** (12-byte header, `:1752`): 0 length u16 (frame bytes), 2 framectrl u16,
  4 center_freq u16 (MHz), 6 band, 7 sta_idx, 8 inst_nbr, 9 rssi s8 (dBm), 12 payload.
  - The payload is the raw received beacon or probe-response frame, with the standard 802.11 layout: BSSID at
    frame offset 16, beacon interval at 32, capability at 34, IEs from 36.
  - The host reads SSID, RSN/WPA and every other IE from that IE block. The channel comes from center_freq
    (`F/rwnx_msg_rx.c:711-761`).

**Connect and disconnect**
- **`sm_connect_req`** (320 bytes, `:2486`):

  | Offset | Field | Size | Value the vendor sends (`F/rwnx_msg_tx.c:3511-3630`) |
  |---|---|---|---|
  | 0 | ssid | 33 | {len, bytes[32]} |
  | 34 | bssid | 6 | target BSSID, or broadcast if not given |
  | 40 | chan | 6 | mac_chan_def; freq 0xFFFF if unknown |
  | 48 | flags | 4 | `CONTROL_PORT_HOST` 0x01, `CONTROL_PORT_NO_ENC` 0x02, `DISABLE_HT` 0x04 (WEP/TKIP pairwise), `WPA_WPA2_IN_USE` 0x08 (any non-WEP group cipher), `MFP_IN_USE` 0x10, `REASSOCIATION` 0x20 (`F/lmac_mac.h:424-434`) |
  | 52 | ctrl_port_ethertype | 2 | copied from cfg80211's `control_port_ethertype`; per the cfg80211 API (not in this tree) that field is big-endian, so the bytes would be 88 8E for EAPOL |
  | 54 | ie_len | 2 | ≤ 256 |
  | 56 | listen_interval | 2 | 0 |
  | 58 | dont_wait_bcmc | 1 | 0 (`listen_bcmc` = true) |
  | 59 | auth_type | 1 | 802.11 algorithm number: open 0, shared key 1, FT 2, SAE 3 |
  | 60 | uapsd_queues | 1 | 0x01 (VO only, `F/rwnx_mod_params.c:69`) |
  | 61 | vif_idx | 1 | from `MM_ADD_IF_CFM` |
  | 64 | ie_buf | 256 | the association-request IEs the host wants added (e.g. RSN IE) |

- **`sm_connect_cfm`** (`:2515`): 0 status (`CO_OK` 0, `CO_BUSY` 8, `CO_OP_IN_PROGRESS` 9: `F/lmac_msg.h:93-104`).
  It only means the request was accepted.
- **`sm_connect_ind`** (852 bytes, `:2524`):
  - fields: 0 status_code u16 (802.11 status; 0 = success), 2 bssid 6, 8 roamed, 9 vif_idx, 10 ap_idx
    (peer station index), 11 ch_idx, 12 qos, 13 acm, 14 assoc_req_ie_len u16, 16 assoc_rsp_ie_len u16,
    20 assoc_ie_buf (800; request IEs then response IEs), 820 aid u16, 822 band, 824 center_freq u16,
    826 width, 828 center_freq1 u32, 832 center_freq2 u32, 836 ac_param[4] u32;
  - host handling: `F/rwnx_msg_rx.c:803-1020`.
- **`sm_disconnect_req`** (4 bytes, `:2560`): 0 reason_code u16, 2 vif_idx.
- **`sm_disconnect_ind`** (`:2575`): 0 reason_code u16, 2 vif_idx, 3 ft_over_ds, 4 reassoc. The host then drops
  the AP station and its queues (`F/rwnx_msg_rx.c:1053-1157`).
- `MM_CONNECTION_LOSS_IND` has no handler in the fdrv (`F/rwnx_msg_rx.c:1501-1519`).

**Keys**
- **`mm_key_add_req`** (44 bytes, `:817`): 0 key_idx, 1 sta_idx, 4 key {length u8 @0, bytes @4, 32 bytes max}
  (36 total, `F/lmac_mac.h:292`), 40 cipher_suite, 41 inst_nbr (vif), 42 spp, 43 pairwise.
- **Pairwise key:** sta_idx = the AP's index (`ap_idx` from `SM_CONNECT_IND`), key_idx left at 0, pairwise 1.
- **Group key:** sta_idx = 0xFF, key_idx = GTK index, pairwise 0 (`F/rwnx_msg_tx.c:641-680`,
  `F/rwnx_main.c:2301-2375`).
- **CFM** (`:835`): 0 status, 1 hw_key_idx. hw_key_idx is the handle for `MM_KEY_DEL_REQ` {0 hw_key_idx} (`:844`).
- **Cipher values** (`F/lmac_mac.h:139-167`): WEP40 0, TKIP 1, CCMP 2, WEP104 3, SMS4 4, BIP-CMAC-128 5,
  GCMP-128 6, GCMP-256 7, CCMP-256 8. WPA2-PSK uses CCMP: a 16-byte TK and GTK.
- **`me_set_control_port_req`** (2 bytes, `:1883`): 0 sta_idx, 1 control_port_open.

## 4. Data path

### 4.1 Host to chip
- **Per frame:** SDIO header (type 0x01, length = 28 + payload), then `hostdesc`, then the payload.
- **The payload is the Ethernet frame minus its 14-byte header.** The driver strips the Ethernet header and moves
  DA/SA/EtherType into the descriptor (`F/rwnx_tx.c:1511-1576`). Inference: the firmware builds the 802.11
  header and LLC/SNAP.

**`hostdesc`** (28 bytes, `F/ipc_shared.h:135-177`)

| Offset | Field | Size | Value |
|---|---|---|---|
| 0 | packet_len | 2 | payload length (no Ethernet header) |
| 2 | flags_ext | 2 | 0 |
| 4 | hostid | 4 | 0 for normal data. For EAPOL (0x888E), WAPI (0x88B4) and some management frames the vendor sets `(1<<31) \| counter` and expects a TX confirm (`F/rwnx_tx.c:646-659`) |
| 8 | eth_dest_addr | 6 | DA |
| 14 | eth_src_addr | 6 | SA (own MAC) |
| 20 | ethertype | 2 | the raw bytes from the Ethernet header, network order (the driver compares the LE-read value with 0x8E88 for EAPOL) |
| 22 | ac | 1 | hardware queue: BK 0, BE 1, VI 2, VO 3 (`F/rwnx_tx.h:21-25`, `F/rwnx_tx.c:617`) |
| 23 | tid | 1 | 802.1D priority when the AP has QoS; 0xFF when it does not (`F/rwnx_tx.c:411-433`). TID-to-queue map: 0→BE, 1,2→BK, 3→BE, 4,5→VI, 6,7→VO (`F/rwnx_main.c:505-523`) |
| 24 | vif_idx | 1 | from `MM_ADD_IF_CFM` |
| 25 | staid | 1 | AP station index (`ap_idx`) |
| 26 | flags | 2 | `TXU_CNTRL_*` (`F/rwnx_tx.h:45-54`); 0 for plain STA data |

- **TX confirm** (config type 0x12; the payload starts at packet offset 4, `F/sdio_host.c:74-118`):
  - word 0 = status: bit 0 tx_done, bit 1 retry_required, bit 2 sw_retry_required, bit 3 acknowledged
    (`F/hal_desc.h:225-234`);
  - word 1 = the counter value that was put in `hostid`.
- **Credit refresh.** The driver relies on reg 0x03 for credits; `ME_TX_CREDITS_UPDATE_IND` only feeds per-queue
  bookkeeping (`F/rwnx_msg_rx.c:785-796`).

### 4.2 Chip to host
- **The first word of `hw_rxhdr` is the SDIO header.** `len` holds the MPDU length, and the next byte holds the
  type (bit 4 clear).
- The 802.11 frame starts at packet offset 60: `sizeof(hw_rxhdr)` = 56, plus 2, plus 2 alignment bytes
  (`F/rwnx_rx.c:2225,2394`).

**`hw_rxhdr`** (56 bytes, `F/rwnx_rx.h:230-320`; bitfields are LSB-first)

| Offset | Content |
|---|---|
| 0 | bits 0-15 len, 16-23 reserved/type, 24-29 mpdu_cnt, 30-31 ampdu_cnt |
| 4 / 8 | tsf_lo / tsf_hi |
| 12 | rx_vect1 (16 bytes, packed): byte 0 format_mod:4 ch_bw:3 pre_type:1, byte 1 antenna_set, bits 16-23 rssi_leg (s8), bits 24-35 leg_length, … rssi1 (s8) at bits 40-47 |
| 28 | rx_vect2 (8 bytes: rcpi1-4, evm1-4) |
| 36 | status word: bit 0 vect2_valid, 1 resp_frame, 2-4 decr_status, 5 fifo_oflow, 6 undef_err, 7 phy_err, 8 fcs_err, 9 addr_mismatch, 10 ga_frame, 11-12 current_ac, 13 frm_successful, 14 desc_done, 15-24 key_sram_index, 25 key_sram_v, 26-27 type, 28-31 subtype |
| 40 | phy_info: band:8, channel_type:8, prim20_freq:16; then center1_freq:16, center2_freq:16 |
| 48 | flags: bit 0 is_amsdu, 1 is_80211_mpdu, 2 is_4addr, 3 new_peer, 4 user_prio (unused), 5 need_reord, 6 upload, 7 is_monitor_vif, 8-15 vif_idx, 16-23 sta_idx, 24-31 dst_idx (0xFF = invalid) |
| 52 | pattern |

- **RX data is not Ethernet-framed.** Frames with the `upload` flag carry a raw 802.11 MPDU. Inference: the hardware has
  already decrypted it (`decr_status` reports the cipher), but the security header is still in place (`F/rwnx_rx.c:2265-2266,2390-2394`).
- **Host conversion to Ethernet** (`F/rwnx_rx.c:2405-2512,2716-2722`):
  1. Header length is 24, +2 for QoS (FC byte 0 bit 7), +4 if FC byte 1 bit 7 (HT control).
  2. Skip the security header by decr_status: CCMP/GCMP 8, TKIP 8, WEP 4, WAPI 18. Values: 0 none, 1 WEP,
     2 TKIP, 3 CCMP128, 4 CCMP256, 5 GCMP128, 6 GCMP256, 7 WAPI (`F/rwnx_rx.h:46-53`).
  3. Skip the 8-byte LLC/SNAP; its last 2 bytes give the EtherType.
  4. Build {DA, SA, EtherType}. From-DS (FC byte 1 & 3 == 2) gives DA = addr1 and SA = addr3.
- **Other host duties:**
  - frames with `is_80211_mpdu` set are management frames for the management path (`F/rwnx_rx.c:2725-2727`);
  - reordering is the host's job when `need_reord` is set (`F/rwnx_rx.c:2771-2785`);
  - A-MSDU splitting and defragmentation are also host-side (`F/rwnx_rx.c:2514-2714`);
  - EAPOL frames bypass reordering (`F/rwnx_rx.c:1962`).

## 5. WPA2-PSK: the host runs the 4-way handshake
There is no PSK, PMK or 4-way offload in this driver or firmware interface. The evidence:
- **No handshake parameters in the connect request.** `sm_connect_req` carries only SSID, BSSID, channel, flags,
  auth type and raw IEs (`F/lmac_msg.h:2486-2513`). Nothing in the message set carries a passphrase, PSK or PMK.
- **No PMK command and no offload features.**
  - The only PMK-related name is an enum value, `VENDOR_NL80211_SUBCMD_SET_PMK`, in `F/aic_vendor.h:287`, and
    `F/aic_vendor.c` has no handler for it.
  - The driver advertises no 4-way-offload feature flags. A search for PMK/PSK/4WAY/PORT_AUTHORIZED in `F/` finds
    nothing relevant.
- **The firmware hands EAPOL to the host.**
  - The host declares `WIPHY_FLAG_CONTROL_PORT_PROTOCOL` (`F/rwnx_main.c:574`).
  - It sets `CONTROL_PORT_HOST` (and `NO_ENC` if asked) plus the EAPOL ethertype in the connect request
    (`F/rwnx_msg_tx.c:3551-3566`).
  - EAPOL then arrives as ordinary data RX, converted to Ethernet and delivered without reordering
    (`F/rwnx_rx.c:1962`).
- **The host transmits EAPOL as ordinary data** with `hostid` requesting a confirm (`F/rwnx_tx.c:646-652`).
- **Keys are installed by the host.** After the handshake, keys come from the supplicant through cfg80211
  `add_key`, which maps to `MM_KEY_ADD_REQ` with cipher CCMP 2: pairwise on the AP's sta_idx, group on 0xFF plus
  the key index (`F/rwnx_main.c:2283-2388`).
- **The host opens the port.** cfg80211 marks the station authorized, and the driver sends
  `ME_SET_CONTROL_PORT_REQ` {sta_idx, 1} (`F/rwnx_main.c:3316-3319`).
- **SAE also needs the host.** SAE without host external authentication is rejected (`F/rwnx_main.c:2563-2568`);
  SAE uses `SM_EXTERNAL_AUTH_REQUIRED_IND/RSP`.

**What this means for UEFI.** The driver must:
- build the RSN IE for `ie_buf` and parse the AP's RSN IE from the scan result;
- run PBKDF2-SHA1 (passphrase to PMK), PRF-384 (PTK) and EAPOL-Key MIC/AES-key-unwrap itself;
- install the TK and GTK with `MM_KEY_ADD_REQ`;
- open the port with `ME_SET_CONTROL_PORT_REQ`.

## 6. Gaps and risks
1. **The WLAN power/enable GPIO and reset timing for the Zero 3W are not in this source.** This build does no
   power sequencing (2.1). The pin must come from the board DT or schematic. A quick grep of `research/sun60iw2-devicetree.txt` for wlan/wifi/aic found nothing, but that dump may be from a different board; the Zero 3W DT has not been checked.
2. **Bus clock and timing.** The vendor never sets the SDIO clock on the D80 (1.2), and the CCCR 0xF2 = 0x7F write
   is unexplained. UEFI must pick a mode and clock. High-speed 50 MHz is the safe start; 150 MHz SDR104 would
   need tuning that this driver does not show.
3. **MISC_INT_STATUS decoding is partly unclear:** the 120/127 byte-mode markers, the "function 2" branch, the
   meaning of bit 3, and why byte mode can appear after it was "disabled" (1.3, 1.5). A polled driver should log
   unknown values and treat them conservatively.
4. **Only interrupt-driven RX is shown**, except for the 1-s OOB poll. Polling reg 0x04 should work
   (`F/aicwf_sdio.c:2533-2551`). Interrupt enables (CCCR 0x04, F1 0x00) may still be needed for the status to
   latch; this is untested.
5. **Single-threaded command timing.**
   - The bring-up issues about 3,000 sequential confirmed memory writes (2.3) and about 340 block writes for
     `fmacfw`. A polled loop must be efficient: one CMD53 write, then poll reg 0x04, read, parse.
   - Confirms and indications interleave on the same pipe. The poll loop must queue indications such as
     `SCANU_RESULT_IND` while waiting for a confirm.
6. **Firmware-version coupling.**
   - Patch-table addresses, the ext-patch list and the firmware pointer words differ between the board's files
     and this tree's (2.3, 2.4). Parse PINF and read the firmware pointers at runtime.
   - Pick one firmware set and keep it with the driver. The board set is proven with this driver build.
7. **Is the BT patch chain required for Wi-Fi?** Unknown. The vendor always runs it for the D80 (2.3). Skipping
   it is untested; keep it.
8. **Capability fields for `ME_CONFIG_REQ`** (HT/VHT/HE caps) are derived from Linux band tables and module
   parameters. Minimal valid values (e.g. HT-only, 20 MHz) are not shown by the source and need testing.
9. **Power save.** `ps_on` defaults to 1 (802.11 power save) and `phy_bw_max` to 80 MHz. This build has no host
   wake path and no SDIO sleep handshake (1.3). For a polled UEFI driver, `ps_on = 0` is the conservative choice;
   that choice is unverified.
10. **Confirms for EAPOL.** The vendor asks for TX confirms on EAPOL/management frames (4.1). Whether the firmware
    needs a non-zero `hostid` to deliver them, and whether ignoring type-0x12 packets is safe, is unknown.
11. **RX tail bytes.** Whether `len` includes the CCMP MIC/FCS at the frame end is not explicit. The host
    allocates 8 extra bytes "for MIC/ICV" (`F/aicwf_txrxif.c:324`) but never trims. Check this on real frames.
12. **Error handling is thin.**
    - Message send never reports a timeout (3.1).
    - The command timeout response (reg 0x02 = 0x02) has no documented recovery.
    - The firmware's panic and assert indications (0x0095/0x0096) carry text and imply a full reload.
13. **Credits are only read from reg 0x03** before data bursts. Messages bypass flow control in the fdrv (1.4).
    The BSP's stricter "credit > 0 and length < credits×1536" rule is the safer one to copy.
14. **The struct layouts are the host's (arm64) layouts.** The firmware accepts them because the vendor driver
    works. Natural alignment and padding must be reproduced exactly; use explicit offsets, not packed structs.
