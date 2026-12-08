#!/usr/bin/env python3
"""devserver.py [--bind ADDR] [--port N] DIR - LAN dev server for InstallOs with HTTP Range support.

Python's built-in http.server ignores Range headers, and the installer fetches one xz block at a time with
"Range: bytes=START-END". This serves DIR read-only and honours a single byte range (206 Partial Content).
Dev/demo use only; a public mirror would be any normal web server or object store (they all support Range).
"""
import argparse, os, re
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer


class RangeHandler(SimpleHTTPRequestHandler):
    def send_head(self):
        rng = self.headers.get('Range')
        path = self.translate_path(self.path)
        if not rng or not os.path.isfile(path):
            return super().send_head()
        m = re.fullmatch(r'bytes=(\d+)-(\d*)', rng.strip())
        size = os.path.getsize(path)
        if not m:
            self.send_error(416); return None
        start = int(m.group(1)); end = int(m.group(2)) if m.group(2) else size - 1
        if start >= size or end < start:
            self.send_response(416); self.send_header('Content-Range', f'bytes */{size}'); self.end_headers(); return None
        end = min(end, size - 1)
        f = open(path, 'rb'); f.seek(start)
        self.send_response(206)
        self.send_header('Content-Type', 'application/octet-stream')
        self.send_header('Content-Range', f'bytes {start}-{end}/{size}')
        self.send_header('Content-Length', str(end - start + 1))
        self.send_header('Accept-Ranges', 'bytes')
        self.end_headers()
        self._remaining = end - start + 1
        return f

    def copyfile(self, source, outputfile):
        left = getattr(self, '_remaining', None)
        if left is None:
            return super().copyfile(source, outputfile)
        while left > 0:
            buf = source.read(min(1 << 20, left))
            if not buf:
                break
            outputfile.write(buf); left -= len(buf)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bind', default='0.0.0.0'); ap.add_argument('--port', type=int, default=8088); ap.add_argument('dir')
    a = ap.parse_args()
    os.chdir(a.dir)
    ThreadingHTTPServer((a.bind, a.port), RangeHandler).serve_forever()


if __name__ == '__main__':
    main()
