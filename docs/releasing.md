# Releasing

Consoles look at the newest GitHub release. On the 3DS they can install it, but only if it is signed with
the key whose public half is in `source/core/update_key.h`. Being able to upload to GitHub is not enough.

## Once: make the key

```bash
python3 tools/release.py keygen
```

It asks for a new passphrase twice, and once more to read the key back. Then:

1. Copy `release-key.pem` somewhere safe outside this folder, and keep the passphrase. **If either is
   lost, everyone has to install the next version by hand.** If someone else gets both, they can make
   updates that consoles accept.
2. Commit `source/core/update_key.h`. Git ignores the private key.

## Every release

1. Raise `APP_VERSION` in `source/core/core.h`. The middle number goes up to 63, the last one to 15.
2. Build everything, run the tests, and try it on a console.
3. Commit, and push.
4. ```bash
   python3 tools/release.py pack "One line about what is new"
   ```
5. On GitHub, make a release with the tag `v` and the version, such as `v0.6.0`. Attach all four files from
   `dist/`: `update.txt`, `kingfisher.cia`, `kingfisher.3dsx`, `kingfisher.nds`.

Consoles only notice releases that are not marked as a draft or pre-release. The file names must stay as
they are. A version that is not higher than the installed one is ignored, so a mistake is fixed by
releasing a higher version, not by going back.
