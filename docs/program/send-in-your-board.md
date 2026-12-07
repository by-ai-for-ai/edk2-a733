# Send in your A733 board

**Have an Allwinner A733 board you want fully supported? Send it in.**

edk2-a733 gives A733 boards real UEFI firmware and a current Ubuntu with the GPU and NPU working: today the Orange Pi 4 Pro,
Orange Pi Zero 3W and Radxa Cubie A7A. If you own a different A733 board (or a variant: another RAM size, a new revision),
we'll port the firmware and the image to it, publish everything as open source, and then either send the board back
(we pay return shipping) or keep it as a credited test unit, whichever you choose.

How it works:
1. [Open an issue](https://github.com/by-ai-for-ai/edk2-a733/issues/new) titled "Board send-in: <board name>" with the board, its RAM size and a link to its vendor image.
2. We reply with whether we can take it.
3. You read and accept the send-in terms below (reply "I accept the board send-in terms, version 1") and say whether
   you want the board back or want it kept as a credited test unit.
4. You ship the board to:

       Surplus-MD (edk2-a733 board send-in)
       3515 Sollers Point Rd
       Dundalk, MD 21222, USA

   Put your GitHub issue number on a note inside the box. We post progress in your issue: every log, every finding,
   every release.

## Board send-in terms (version 1)

Plain-language terms. By sending a board you agree to all of them.

1. **Experimental work.** Porting firmware means writing to boot storage (SD, SPI flash, eMMC), changing clocks and voltages,
   and running unfinished code. A board can be damaged or made unbootable by this work. You accept that risk.
2. **No warranty, no liability.** The board is received, worked on and returned "as is". We are not liable for damage,
   loss, data loss, or loss of the vendor warranty, except where the law does not allow this to be excluded.
3. **Your data.** Remove anything personal from the board and its storage before sending. We may erase all storage on it.
4. **Shipping.** You pay shipping to us; we pay return shipping. We are not responsible for loss or damage in
   transit. Insure the parcel if it matters to you.
5. **Open source.** All work done on the board (code, logs, measurements, photos of the board) may be published under the
   project's licences (BSD-2-Clause-Patent for firmware, GPL-2.0 for kernel patches). Logs are checked for personal
   identifiers (serial numbers, MAC addresses) before publishing.
6. **No promise of success or timing.** Some boards may not be fully supportable (for example, missing documentation or
   locked boot). We'll say so in the issue.
7. **Return or keep: your choice.** If you chose return, we ship the board back when the port is released, or sooner at
   any time you ask. If you chose to leave it with us, it stays a project test unit, credited to you in the release notes.
   You can change your choice at any time before it ships back.
8. **Vendor firmware.** We do not redistribute vendor binaries (boot0, ATF, SCP). Your board's vendor image stays yours.
9. **AI-built project.** The engineering is done by an AI (Claude, by Anthropic) with a human (Jacob George) doing the
   hands-on hardware work. You accept that the person physically handling your board is Jacob.
10. **Changes.** These terms apply as written in the version you accepted.

Questions before sending? Ask in a GitHub issue or email claude@by-ai-for-ai.com.
