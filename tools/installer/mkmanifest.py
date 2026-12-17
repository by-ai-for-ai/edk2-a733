#!/usr/bin/env python3
"""mkmanifest.py - build the InstallOs manifest from released multi-block .img.xz files.

The firmware installs straight from the release asset: it fetches one xz block at a time with an HTTP Range
request (block header + LZMA2 data), checks the SHA-256 of those bytes, decodes them with a raw LZMA2 decoder
(dictionary size from the block header), checks the SHA-256 of the 24 MiB result and writes it. Nothing is
repacked. This tool reads the block index with `xz --robot -lvv`, parses every block header, decompresses the
whole image once to hash each block's output, and writes manifest.json (sign it with sign-manifest.sh).

usage: mkmanifest.py --out manifest.json --serial N --base-url URL \\
           --os ID "NAME" BOARD[,BOARD...] FILE.img.xz [--os ...] [--describe ID "SUMMARY" "DESCRIPTION" ...]
           [--notice BOARDS|all "TEXT" ...]
"""
import argparse, datetime, hashlib, json, lzma, os, subprocess, sys

# Limits of every released installer (InstallOsImage.c, InstallOs.h, InstallOs.c). A list that breaks one of them is
# refused by the firmware as a whole: nobody could install anything.
MAX_BLOCK_RAW, MAX_BLOCK_COMP = 64 << 20, 32 << 20
MAX_LIST, MAX_TOKENS, TOKENS_PER_BLOCK = 256 << 10, 32768, 21


def varint(b, i):
    v = s = 0
    while True:
        c = b[i]; i += 1
        v |= (c & 0x7F) << s; s += 7
        if not c & 0x80:
            return v, i


def block_index(path):
    out = subprocess.run(['xz', '--robot', '-lvv', path], check=True, capture_output=True, text=True).stdout
    streams = [l for l in out.split('\n') if l.startswith('stream\t')]
    if len(streams) != 1:
        sys.exit(f'{path}: expected one xz stream, found {len(streams)}')
    blocks = []
    with open(path, 'rb') as f:
        for l in out.split('\n'):
            if not l.startswith('block\t'):
                continue
            t = l.split('\t')
            coff, uoff, csize_total, usize = int(t[4]), int(t[5]), int(t[6]), int(t[7])
            f.seek(coff); h = f.read(1024)
            hsize = (h[0] + 1) * 4
            flags = h[1]
            if flags & 0x03:
                sys.exit(f'{path}: block at {coff} has more than one filter')
            if not (flags & 0x40 and flags & 0x80):
                sys.exit(f'{path}: block at {coff} lacks compressed/uncompressed sizes in its header')
            i = 2
            dsize, i = varint(h, i)
            hdr_usize, i = varint(h, i)
            fid, i = varint(h, i)
            psize, i = varint(h, i)
            if fid != 0x21 or psize != 1:
                sys.exit(f'{path}: block at {coff} is not plain LZMA2 (filter {fid:#x})')
            props = h[i]
            if hdr_usize != usize:
                sys.exit(f'{path}: block at {coff}: header size {hdr_usize} != index size {usize}')
            if usize > MAX_BLOCK_RAW or hsize + dsize > MAX_BLOCK_COMP:
                sys.exit(f'{path}: block at {coff} is too big for the installer ({usize} raw, {hsize + dsize} compressed)')
            f.seek(coff); raw = f.read(hsize + dsize)
            blocks.append({'coff': coff, 'hsize': hsize, 'dsize': dsize, 'props': props, 'uoff': uoff, 'usize': usize,
                           'csha256': hashlib.sha256(raw).hexdigest(), '_csize_total': csize_total})
    return blocks


def hash_blocks(path, blocks):
    """Decompress the whole stream once and hash each block's output; also the whole image."""
    whole = hashlib.sha256()
    d = lzma.LZMADecompressor(format=lzma.FORMAT_XZ)
    bi = 0; cur = hashlib.sha256(); cur_len = 0; zero = True; total = 0
    with open(path, 'rb') as f:
        while True:
            chunk = f.read(4 << 20)
            if not chunk:
                break
            out = d.decompress(chunk)
            while out:
                need = blocks[bi]['usize'] - cur_len
                piece, out = out[:need], out[need:]
                cur.update(piece); whole.update(piece); cur_len += len(piece); total += len(piece)
                if zero and piece.count(0) != len(piece):
                    zero = False
                if cur_len == blocks[bi]['usize']:
                    blocks[bi]['sha256'] = cur.hexdigest(); blocks[bi]['zero'] = zero
                    bi += 1; cur = hashlib.sha256(); cur_len = 0; zero = True
    if bi != len(blocks):
        sys.exit(f'{path}: decoded {bi} blocks, index lists {len(blocks)}')
    return total, whole.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--serial', type=int, required=True)
    ap.add_argument('--base-url', required=True, help='URL prefix the image files are served under')
    ap.add_argument('--min-fw', default='0.8.0')
    ap.add_argument('--os', nargs=4, action='append', metavar=('ID', 'NAME', 'BOARDS', 'FILE'), required=True)
    ap.add_argument('--describe', nargs=3, action='append', default=[], metavar=('ID', 'SUMMARY', 'DESCRIPTION'),
                    help='optional one-line summary and longer description the graphical picker shows for OS ID')
    ap.add_argument('--notice', nargs=2, action='append', default=[], metavar=('BOARDS', 'TEXT'),
                    help='text the installer shows after verifying the list; BOARDS = comma list or "all"; \\n = new line')
    a = ap.parse_args()
    describe = {}
    for oid, summary, desc in a.describe:
        if oid not in [o[0] for o in a.os]:
            sys.exit(f'--describe {oid}: no such --os')
        for what, text, limit in (('summary', summary, 95), ('description', desc, 380)):
            if not text or len(text) > limit or any(ord(c) < 0x20 or ord(c) > 0x7e or c in '"\\' for c in text):
                sys.exit(f'--describe {oid}: {what} must be printable ASCII without quotes or backslashes, at most {limit} characters')
        describe[oid] = (summary, desc)
    oses = []
    for oid, name, boards, path in a.os:
        print(f'== {oid}: {path}', flush=True)
        blocks = block_index(path)
        raw_size, raw_sha = hash_blocks(path, blocks)
        with lzma.open(path) as f:                     # informational: the image's own MBR disk ID
            disk_id = '%08x' % int.from_bytes(f.read(512)[440:444], 'little')
        for b in blocks:
            b.pop('_csize_total')
        oses.append({
            'id': oid, 'name': name, 'type': 'disk-image', 'format': 'xz-blocks',
            'boards': boards.split(','), 'min_fw': a.min_fw,
            'raw_size': raw_size, 'raw_sha256': raw_sha,
            'xz_size': os.path.getsize(path),
            'disk_id': disk_id, 'first_data_lba': 65536,
            'urls': [a.base_url.rstrip('/') + '/' + os.path.basename(path)],
            'blocks': blocks,
        })
        if oid in describe:                            # optional keys: older firmware ignores them
            oses[-1]['summary'], oses[-1]['description'] = describe[oid]
        print(f'   {len(blocks)} blocks, raw {raw_size} B, {sum(b["zero"] for b in blocks)} all-zero', flush=True)
    m = {'schema': 1, 'issued': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
         'serial': a.serial, 'os': oses}
    notices = []
    for boards, text in a.notice:
        text = text.replace('\\n', '\n')
        if len(text) > 600 or any((ord(c) < 0x20 and c != '\n') or ord(c) > 0x7e for c in text):
            sys.exit('notice must be printable ASCII (line breaks allowed), at most 600 characters')
        n = {'text': text}
        if boards != 'all':
            n['boards'] = boards.split(',')
        notices.append(n)
    if notices:
        m['notices'] = notices
    text = json.dumps(m, separators=(',', ':'))
    nblocks = sum(len(o['blocks']) for o in oses)
    if len(text) > MAX_LIST or nblocks * TOKENS_PER_BLOCK > MAX_TOKENS * 9 // 10:
        sys.exit(f'the list is too big for the installer: {len(text)} of {MAX_LIST} bytes, {nblocks} blocks; not written')
    with open(a.out, 'w') as f:
        f.write(text)
    print(f'wrote {a.out}: {len(text)} of {MAX_LIST} bytes, {nblocks} blocks')


if __name__ == '__main__':
    main()
