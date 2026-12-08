// Host harness for ByaiJson: reads JSON from stdin, prints "OK <tokens>" or "ERR <code>", plus a dump of
// the manifest fields InstallOs reads when the input is a manifest. Build: see run_tests.py.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../../../Silicon/Allwinner/A733Pkg/Application/InstallOs/ByaiJson.h"

static char buf[1 << 20];
static BYAI_JSON_TOKEN tok[4096];

int main (int argc, char **argv) {
  size_t n = fread (buf, 1, sizeof buf, stdin);
  INTN c = ByaiJsonParse (buf, n, tok, argc > 1 ? (UINTN)atoi (argv[1]) : 4096);
  if (c < 0) { printf ("ERR %lld\n", (long long)c); return 0; }
  printf ("OK %lld\n", (long long)c);
  if (tok[0].Type == ByaiJsonObject) {
    UINT64 v; char s[256];
    INTN sc = ByaiJsonObjectGet (buf, tok, c, 0, "schema");
    if (sc >= 0 && ByaiJsonToU64 (buf, tok, sc, &v)) printf ("schema %llu\n", (unsigned long long)v);
    INTN os = ByaiJsonObjectGet (buf, tok, c, 0, "os");
    if (os >= 0 && tok[os].Type == ByaiJsonArray) {
      for (INTN i = 0; i < tok[os].Size; i++) {
        INTN e = ByaiJsonArrayGet (tok, c, os, i);
        INTN id = ByaiJsonObjectGet (buf, tok, c, e, "id");
        INTN nm = ByaiJsonObjectGet (buf, tok, c, e, "name");
        if (id >= 0 && ByaiJsonCopyString (buf, tok, id, s, sizeof s)) printf ("os[%lld].id %s\n", (long long)i, s);
        if (nm >= 0 && ByaiJsonCopyString (buf, tok, nm, s, sizeof s)) printf ("os[%lld].name %s\n", (long long)i, s);
      }
    }
  }
  // escape round trip for the log encoder
  char out[512]; UINTN u = ByaiJsonEscape (out, sizeof out, 0, "quote\" back\\ tab\t nl\n \x01 caf\xc3\xa9");
  printf ("ESC %llu %s\n", (unsigned long long)u, out);
  return 0;
}
