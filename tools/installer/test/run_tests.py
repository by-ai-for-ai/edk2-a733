#!/usr/bin/env python3
"""Host tests for ByaiJson (InstallOs). Builds json_host with ASan/UBSan, then:
  1. hand-picked valid/invalid cases with expected results,
  2. a real manifest: fields extracted match Python's json,
  3. differential fuzz: random mutations of the manifest; ByaiJson must never crash and must accept exactly
     what a strict JSON parser accepts (Python json with NaN/Infinity rejected, depth <= 16)."""
import json, os, random, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "../../../Silicon/Allwinner/A733Pkg/Application/InstallOs/ByaiJson.c")
BIN = os.path.join(HERE, "json_host")
subprocess.run(["cc", "-std=c11", "-O1", "-g", "-Wall", "-Werror", "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all", "-DBYAI_HOST_TEST", "-o", BIN, os.path.join(HERE, "json_host.c"), SRC],
               check=True)

def run(data, maxtok=None):
    r = subprocess.run([BIN] + ([str(maxtok)] if maxtok else []), input=data, capture_output=True)
    if r.returncode != 0 or r.stderr:
        raise SystemExit("CRASH/SANITIZER on %r:\n%s" % (data[:200], r.stderr.decode(errors="replace")[:2000]))
    return r.stdout.decode()

def strict_ok(data):
    def bad(x): raise ValueError(x)
    try:
        v = json.loads(data.decode("utf-8"), parse_constant=bad)
    except Exception:
        return False
    def depth(o, d=1):
        if isinstance(o, dict): return max([d] + [depth(x, d + 1) for x in o.values()])
        if isinstance(o, list): return max([d] + [depth(x, d + 1) for x in o])
        return d - 1
    return depth(v) <= 16

fails = 0
def check(name, cond):
    global fails
    print(("PASS " if cond else "FAIL ") + name)
    fails += 0 if cond else 1

cases = [
    (b'{}', True), (b'[]', True), (b' {"a":1} ', True), (b'"x"', True), (b'0', True), (b'-0.5e+3', True),
    (b'{"a":[1,2,{"b":null}],"c":"\\u00e9\\n"}', True), (b'true', True),
    (b'', False), (b'{', False), (b'{"a":1,}', False), (b'[1,]', False), (b'{"a" 1}', False), (b'{"a":1}}', False),
    (b'{"a":1} x', False), (b'[1 2]', False), (b'01', False), (b'1.', False), (b'-', False), (b'.5', False),
    (b'"\x01"', False), (b'"\\x"', False), (b'"\\u12g4"', False), (b'"abc', False), (b'NaN', False),
    (b'{1:2}', False), (b'[}', False), (b'tru', False), (b'nulls', False), (b'1 2', False),
    (b'[' * 16 + b']' * 16, True), (b'[' * 17 + b']' * 17, False),
]
for data, want in cases:
    got = run(data).startswith("OK")
    check("case %-40r -> %s" % (data[:40], "accept" if want else "reject"), got == want)

check("token budget enforced", run(b'[1,2,3,4]', maxtok=3).startswith("ERR -1"))

man = json.dumps({"schema": 1, "issued": "2026-12-08T00:00:00Z", "serial": 3, "os": [
    {"id": "ubuntu-26.04-xfce-r4.1", "name": "Ubuntu 26.04 \"XFCE\"", "boards": ["cubie-a7a"], "raw_size": 0},
    {"id": "debian-13", "name": "Debian 13 \u00e9", "boards": ["opizero3w", "cubie-a7a"], "raw_size": 12345}]}).encode()
out = run(man)
check("manifest parses", out.startswith("OK"))
check("schema read", "schema 1" in out)
check("os ids read", "os[0].id ubuntu-26.04-xfce-r4.1" in out and "os[1].id debian-13" in out)
check("escaped quote decoded", 'os[0].name Ubuntu 26.04 "XFCE"' in out)
check("non-ASCII made safe", "os[1].name Debian 13 ?" in out)
esc = [l for l in out.splitlines() if l.startswith("ESC ")][0].split(" ", 2)[2]
check("escape output is valid JSON string content", json.loads('"' + esc + '"') == 'quote" back\\ tab\t nl\n \x01 caf??')

random.seed(7331)
mismatch = 0
for i in range(4000):
    d = bytearray(man)
    for _ in range(random.randint(1, 4)):
        op = random.random(); p = random.randrange(len(d) + 1)
        if op < 0.4 and len(d): d[min(p, len(d) - 1)] = random.choice(b'{}[]":,\\0123456789eE.-+ tfnrua\x01\x7f')
        elif op < 0.7: d.insert(p, random.choice(b'{}[]":,\\0-+e. '))
        elif len(d): del d[min(p, len(d) - 1)]
    data = bytes(d)
    got = run(data).startswith("OK")
    if got != strict_ok(data):
        mismatch += 1
        if mismatch <= 5: print("  mismatch:", data[:120], "ours", got)
check("fuzz 4000 mutations: no crash, agrees with strict JSON (%d mismatches)" % mismatch, mismatch == 0)
print("FAILURES:", fails)
sys.exit(1 if fails else 0)
