# OS installer: manifest signing tools

The firmware's "Install an OS (network)" entry (`Silicon/Allwinner/A733Pkg/Application/InstallOs`) only trusts an
OS list that carries a valid signature from a key compiled into the firmware. Trust comes from that signature, not
from TLS, so the list and images may be served over plain HTTP.

## Signature scheme (firmware and tools must agree)

| | |
|---|---|
| Algorithm | RSA-PSS over the exact bytes of `manifest.json` |
| Digest / MGF | SHA-256 / MGF1-SHA-256 |
| Salt length | 32 bytes (EDK2's `RsaPssVerify` requires salt length = digest length) |
| Key | RSA-3072, public exponent 65537 |
| Signature file | `manifest.json.sig`, raw, exactly the modulus length (384 bytes) |
| Key id | first 8 bytes of SHA-256 over the DER SubjectPublicKeyInfo (logged by the firmware) |

The firmware checks the signature before it parses a single byte of the manifest, caps the manifest at 256 KiB
and the signature fetch at 4 KiB, and rejects any signature that is not exactly the modulus length.

## Tools

- `sign-manifest.sh <private-key.pem> <manifest.json>` writes `manifest.json.sig` and verifies it again with the
  public key before exiting.
- `keyhdr.py <public-key.pem> <symbol> [label]` prints the C header (modulus, exponent, key id) the firmware embeds.
- `test/run_tests.py` builds the manifest JSON tokenizer for the host with ASan/UBSan and runs fixed cases plus a
  4000-input differential fuzz against a strict JSON parser.

## Keys

- **Development key** (`manifest-dev-pub.pem`, key id `be52a04f02164647`): the firmware trusts it only when built
  with `-D A733_INSTALLER=TRUE -D A733_INSTALLER_DEV_KEY=TRUE`. Its private half lives outside this repository.
  Never ship firmware built with it.
- **Release key**: not created yet. It will be generated and kept offline; its public half gets added to
  `InstallOsVerify.c` next to a spare key, so a compromised or lost key can be rotated.

## Open

- Replay: an attacker who can serve files could re-serve an *older* validly signed manifest. The manifest carries a
  `serial`; the firmware should store the highest serial it has accepted and refuse lower ones (not implemented yet).
