#!/usr/bin/env python3
"""range_decode_test.py MANIFEST [OS_ID] - do on the host exactly what InstallOs does per block.

For every block of the OS entry: HTTP Range GET of [coff, coff+hsize+dsize), check csha256, decode the dsize bytes
after the header with a RAW LZMA2 decoder (dictionary size from the header's props byte), check the output length
and sha256. All-zero blocks are not fetched (the installer writes zeros). Proves the manifest + server + per-block
decoding before any firmware code exists.
"""
import hashlib, json, lzma, sys, time, urllib.request


def dict_size(props):
    if props > 40:
        raise ValueError(f'bad LZMA2 props {props}')
    return 0xFFFFFFFF if props == 40 else (2 | (props & 1)) << (props // 2 + 11)


def main():
    m = json.load(open(sys.argv[1]))
    o = next(x for x in m['os'] if len(sys.argv) < 3 or x['id'] == sys.argv[2])
    url = o['urls'][0]
    t0 = time.time(); fetched = 0; whole = hashlib.sha256(); ok = 0
    for n, b in enumerate(o['blocks']):
        if b['zero']:
            out = bytes(b['usize'])
        else:
            end = b['coff'] + b['hsize'] + b['dsize'] - 1
            req = urllib.request.Request(url, headers={'Range': f'bytes={b["coff"]}-{end}'})
            with urllib.request.urlopen(req) as r:
                if r.status != 206:
                    sys.exit(f'block {n}: HTTP {r.status}, server ignored Range')
                raw = r.read()
            fetched += len(raw)
            if hashlib.sha256(raw).hexdigest() != b['csha256']:
                sys.exit(f'block {n}: compressed bytes hash mismatch')
            dec = lzma.LZMADecompressor(format=lzma.FORMAT_RAW,
                                        filters=[{'id': lzma.FILTER_LZMA2, 'dict_size': dict_size(b['props'])}])
            out = dec.decompress(raw[b['hsize']:], max_length=b['usize'] + 1)
            if len(out) != b['usize']:
                sys.exit(f'block {n}: decoded {len(out)} bytes, want {b["usize"]}')
        if hashlib.sha256(out).hexdigest() != b['sha256']:
            sys.exit(f'block {n}: decoded bytes hash mismatch')
        whole.update(out); ok += 1
    ok_whole = whole.hexdigest() == o['raw_sha256']
    dt = time.time() - t0
    print(f'{o["id"]}: {ok}/{len(o["blocks"])} blocks verified, {fetched/1e6:.0f} MB fetched by Range in {dt:.0f} s, '
          f'whole-image sha256 {"MATCHES" if ok_whole else "MISMATCH"}')
    sys.exit(0 if ok_whole else 1)


if __name__ == '__main__':
    main()
