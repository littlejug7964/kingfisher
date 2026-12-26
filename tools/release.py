#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Signs releases, so that consoles only install what the key's owner made.

  release.py keygen              once: makes release-key.pem and puts its public
                                 half into source/core/update_key.h
  release.py pack "What is new"  after building everything: fills dist/ with the
                                 files to attach to the GitHub release

The key is protected by a passphrase that openssl asks for. It is never
committed. Keep a copy somewhere else: without it, consoles that have this
version cannot update themselves any more. See docs/releasing.md.
"""
import argparse, hashlib, os, re, shutil, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER = os.path.join(ROOT, "source/core/update_key.h")
FILES = {"cia": "kingfisher.cia", "3dsx": "kingfisher.3dsx", "nds": "kingfisher.nds"}


def stop(text):
    sys.exit("release.py: " + text)


def openssl(*args, **kw):
    try:
        return subprocess.run(["openssl", *args], check=True, stdout=subprocess.PIPE, **kw).stdout
    except FileNotFoundError:
        stop("openssl is not installed. The dev container has it.")
    except subprocess.CalledProcessError:
        stop("openssl failed, see above")


def read(path, mode="r"):
    with open(path, mode) as f:
        return f.read()


def built_in_key():
    m = re.search(r"#define UPDATE_KEY (.*?)\n#endif", read(HEADER), re.S)
    return bytes(int(x, 0) for x in re.findall(r"0x[0-9a-f]+|\d+", m.group(1)))


def keygen(key):
    if os.path.exists(key):
        stop(f"{key} exists already. Consoles would stop accepting updates signed with a new one.")
    if len(built_in_key()) > 1:
        stop("update_key.h has a key already. Its private half is needed, not a new one.")
    old = os.umask(0o077)
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256", "-aes-256-cbc", "-out", key)
    os.umask(old)
    print("Once more, to read the public half:")
    pub = openssl("pkey", "-in", key, "-pubout", "-outform", "DER")
    rows = [", ".join(f"0x{b:02x}" for b in pub[i:i + 12]) for i in range(0, len(pub), 12)]
    text = read(HEADER)
    with open(HEADER, "w", newline="\n") as f:
        f.write(re.sub(r"(#define UPDATE_KEY ).*?(\n#endif)",
                       lambda m: m.group(1) + "\\\n    " + ", \\\n    ".join(rows) + m.group(2), text, flags=re.S))
    print(f"\nMade {key}. Back it up now, with its passphrase, outside this folder.\n"
          "Commit source/core/update_key.h, then build again.")


def cia_version(d):
    head, _, _, cert, ticket, _ = struct.unpack("<IHHIII", d[:20])
    up = lambda x: (x + 63) & ~63
    v = struct.unpack(">H", d[up(head) + up(cert) + up(ticket) + 0x1DC:][:2])[0]
    return f"{v >> 10}.{v >> 4 & 63}.{v & 15}"


def pack(key, notes):
    version = re.search(r'#define APP_VERSION\s+"([^"]+)"', read(os.path.join(ROOT, "source/core/core.h"))).group(1)
    pub = built_in_key()
    if len(pub) < 2:
        stop("no key yet. Run: tools/release.py keygen")
    if not os.path.exists(key):
        stop(f"{key} is missing")
    if "\n" in notes or len(notes.encode()) > 199:
        stop("the notes must be one line of at most 199 bytes")
    data = {}
    for kind, name in FILES.items():
        path = os.path.join(ROOT, name)
        if not os.path.exists(path):
            stop(f"{name} is missing. Build everything first.")
        data[kind] = d = read(path, "rb")
        if (cia_version(d) != version) if kind == "cia" else (version.encode() + b"\0" not in d or pub not in d):
            stop(f"{name} is not version {version} with the current key. Build it again.")
    text = f"kingfisher-update 1\nversion {version}\nnotes {notes}\n"
    text += "".join(f"{k} {len(d)} {hashlib.sha256(d).hexdigest()}\n" for k, d in data.items())
    sig = openssl("dgst", "-sha256", "-sign", key, input=text.encode())

    dist = os.path.join(ROOT, "dist")
    shutil.rmtree(dist, ignore_errors=True)
    os.makedirs(dist)
    # Check it the way a console does, with the key that is built in
    tmp = [os.path.join(dist, x) for x in ("pub.der", "sig")]
    for path, content in zip(tmp, (pub, sig)):
        with open(path, "wb") as f:
            f.write(content)
    r = subprocess.run(["openssl", "dgst", "-sha256", "-verify", tmp[0], "-keyform", "DER", "-signature", tmp[1]],
                       input=text.encode(), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    for path in tmp:
        os.remove(path)
    if r.returncode:
        stop("this key does not belong to source/core/update_key.h")
    with open(os.path.join(dist, "update.txt"), "w", newline="\n") as f:
        f.write(text + "sig " + sig.hex() + "\n")
    for kind, name in FILES.items():
        with open(os.path.join(dist, name), "wb") as f:
            f.write(data[kind])
    print(f"dist/ is ready. Make release v{version} on GitHub with all four files in it.")


p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument("command", choices=["keygen", "pack"])
p.add_argument("notes", nargs="?", help="one line about what is new, for pack")
p.add_argument("--key", default=os.environ.get("KINGFISHER_KEY", os.path.join(ROOT, "release-key.pem")))
a = p.parse_args()
if a.command == "keygen":
    keygen(a.key)
elif not a.notes:
    stop('say what is new: release.py pack "..."')
else:
    pack(a.key, a.notes)
