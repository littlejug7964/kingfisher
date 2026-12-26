#!/usr/bin/env python3
"""Packs root certificates into assets/roots.bin.

usage: mkcerts.py roots.bin cert.pem [more.pem ...]
Layout: u32 count, then for each: u32 FNV-1a of the DER subject name,
u32 length, DER bytes padded to 4. The console looks roots up by the issuer
of the chain it was sent, so only the ones needed are ever parsed.
"""
import struct, sys
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding

def fnv(b):
    h = 2166136261
    for c in b:
        h = (h ^ c) * 16777619 & 0xFFFFFFFF
    return h

certs = {}
for path in sys.argv[2:]:
    for c in x509.load_pem_x509_certificates(open(path, "rb").read()):
        certs[c.public_bytes(Encoding.DER)] = fnv(c.subject.public_bytes())
with open(sys.argv[1], "wb") as f:
    f.write(struct.pack("<I", len(certs)))
    for der, h in sorted(certs.items(), key=lambda x: x[1]):
        f.write(struct.pack("<II", h, len(der)) + der + b"\0" * (-len(der) % 4))
print(sys.argv[1], len(certs), "roots")
