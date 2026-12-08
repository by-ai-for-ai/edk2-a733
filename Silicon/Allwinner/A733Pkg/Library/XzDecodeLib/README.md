# XzDecodeLib

Decodes one LZMA2-compressed `.xz` block, so InstallOs can install a release `.img.xz` block by block: each block
is fetched with an HTTP Range request, its bytes are checked against the signed manifest's SHA-256, then decoded
here, and the output is checked against the manifest again.

`xz/` holds four files from [XZ Embedded](https://github.com/tukaani-project/xz-embedded) at commit
`52f2742ffcc8e19ad8fed94c03b8b16337b28bd0` (2026-11-20), **unmodified** (`UPSTREAM-SHA256SUMS`):
`linux/lib/xz/xz_dec_lzma2.c`, `xz_lzma2.h`, `xz_private.h` and `linux/include/linux/xz.h`, with XZ Embedded's
`COPYING`. Licence: **0BSD** ("Permission to use, copy, modify, and/or distribute this software for any purpose with
or without fee is hereby granted"), compatible with this project's BSD-2-Clause-Patent.

Ours: `xz/xz_config.h` (maps XZ Embedded's helpers onto EDK2 calls), `XzDecodeLib.c` (the wrapper and that glue),
and `Include/Library/XzDecodeLib.h`. Only the single-call decoder is built (`XZ_DEC_SINGLE`): the output buffer is
the dictionary, so decoding allocates only the small decoder state.
