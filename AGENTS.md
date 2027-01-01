# AGENTS.md

Rules for AI agents and people working on Kingfisher, an IRC client in C for the Nintendo DS/DSi
(BlocksDS) and the Nintendo 3DS (devkitARM, libctru). It is made to sit behind the soju bouncer.
`README.md` covers features, controls and toolchain setup.

## Layout

| Path | Contents | Console code allowed? |
|---|---|---|
| `source/core/` | IRC protocol, buffers, config. Also runs on a PC for the tests. | No |
| `source/ui/` | Touch screen, conversation view, themes, start-up | Only through `ui.h` |
| `source/net/` | Sockets, TLS, certificate checks | Only through `net.h` |
| `source/nds/` | DS: drawing, top screen, input, storage, Wi-Fi | Yes |
| `source/ctr/` | 3DS: the same, plus fonts for wide mode | Yes |
| `third_party/` | Unchanged code from others, with version and checksum in its `README.md` | - |
| `arm7/` | DS ARM7 program: BlocksDS' default plus a Wi-Fi keep-awake | Yes |
| `tests/` | Unit tests and a live test against soju, run on a PC | No |
| `tools/`, `assets/` | Font and certificate packers, the 3DS icon and banner, and their checked-in output | - |

- Shared code never includes `<nds.h>` or `<3ds.h>` itself. Put a console difference behind a
  function declared in `ui.h`, `net.h` or `core.h`, and implement it in `source/nds/` and
  `source/ctr/`.
- **Known exception:** `ui.h` still includes each console's `platform.h`, and shared code has some
  `#ifdef __3DS__` / `__NDS__`. Don't add more where a function or a constant in `platform.h`
  would do. Removing them is welcome as a separate refactoring.
- Take screen sizes from `platform.h` and the font, never as numbers in shared code:
  - DS: both screens 256x192.
  - 3DS: top 400x240, or 800x240 in wide mode; bottom 320x240. Wide mode is 2D, with pixels half as
    wide. It does not exist on the original 2DS, so 400 pixels must always work.
  - The 3D interface has 400 pixels, and `gfx_*` draws each thing for both eyes, moved by `gfx_depth()`. Fill the
    background of an area at depth 0 first, or one eye sees a gap at its edge.

## Build and test

```bash
make                    # kingfisher.nds
make -f Makefile.3ds    # kingfisher.3dsx
make -f Makefile.3ds cia  # kingfisher.cia, needs makerom 0.18.4
make check              # unit tests on the PC
make -C tests test_live # needs the soju and ergo servers described in test_live.c
```

- `.devcontainer/` has both toolchains, and `.vscode/tasks.json` runs the commands above. Keep them in
  step with the makefiles.
- A change to shared code must build for both consoles. If a toolchain is missing, say which build
  was not done.
- Add no compiler warnings under the flags in the makefiles, and don't silence one without fixing
  its cause.
- Protocol, buffer and config changes need a unit test. Bug fixes need one that fails without the
  fix, where the PC can reproduce the bug.
- UI changes: look at the result in an emulator (melonDS, Azahar) on both consoles. On the 3DS check
  both 800 and 400 pixels.
- Report exactly what was checked and where. Emulator results are not hardware results: Wi-Fi, wide
  mode, speed and closing the lid need a real console.

## Security

- Everything from the network is hostile: IRC lines, tags, nicknames, history, certificates. Check
  lengths and counts before copying, and handle truncated or missing fields. A bad message may be
  dropped, but never crash the client.
- What loads without being asked for, such as previews, must use `REACH_PUBLIC`: other people choose those
  addresses and could make the console talk to devices at home.
- Files are shared with the login of the bouncer (`share.c`). It must never go to another server, so no redirects,
  and never in the clear if the IRC connection is protected.
- Don't use `assert` for bad input. It is only for mistakes in our own code.
- Never weaken certificate checks: no skipped verification, ignored dates or automatic trust. The
  only ways round them are the fingerprint dialog and `dangerously_accept_invalid_certs`, both
  chosen by the user.
- Updates are installed only if `update.txt` is signed with the key in `source/core/update_key.h` and the
  file matches its checksum, also when read back from the card. Don't add a way around that. Never
  replace the key or touch `release-key.pem`; see `docs/releasing.md`.
- Without a real source of random numbers, TLS must fail rather than go on.
- Never log or display passwords, or put real ones in tests, examples, screenshots or commits.
  `config.toml` stays out of the repository.

## Memory and speed

- The original DS has 4 MB of RAM and a 67 MHz CPU without floating point. The 3DS may keep more.
  Limits are set per console, such as `MEMORY_BUDGET` in `buffer.c` and `MAX_CONNS` in `net.c`.
- Allocating while running is fine, since messages arrive at any time. Whatever grows with network
  data needs a limit, and every allocation needs an owner that frees it.
- Allocate nothing while drawing, and redraw only when something changed.
- Keep large buffers off the stack. No variable-length arrays.
- No floating point in shared code.
- Keep slow work off the UI thread; networking and TLS have their own.
- Flush the data cache before DMA, the GPU or the other CPU reads memory that the CPU wrote.

## Style

- C11 with GNU extensions. No C++.
- Match the file you are in: 4 spaces, braces on their own line, lines up to about 100 characters.
- Functions, variables and struct fields `snake_case`, usually with a module prefix (`gfx_fill`,
  `buffer_trim`). Types `PascalCase`. Macros and enum values `UPPER_CASE`. File-local functions and
  variables are `static`, without a prefix.
- Use `<stdint.h>` types for stored data, network data and hardware registers. Plain `int` is fine
  elsewhere. Use `const` for pointers that are only read through.
- Release resources on every path. Use `goto` for cleanup only where it is the clearer way.
- Comments explain why, not what. New source files start with an SPDX licence line.

## Looks odd, is deliberate

Understand and retest these before touching them:

- **`arm7/source/main.c`** rewrites a Wi-Fi register every second. Without it, DS mode reception
  stopped after 65.5 seconds in melonDS.
- **Hidden networks** (`source/nds/wifi.c`, `dswifi_shared.h`): DSWiFi can't name them, so we join by
  hardware address and put the name into its data. This depends on the DSWiFi version and is
  checked when the program starts.
- **`gfxSetWide`** only takes effect at the next buffer swap, which `gfx_present` does.
- **3DS connect results** (`net_connect_done` in `source/ctr/system.c`): a real console still reports
  "in progress" (-26) after a successful connect, and libctru's `select()` misses refused ones.
  Emulators don't show either.
- **3DS services with few slots** (`open_briefly` in `source/ctr/system.c`): `gsp::Lcd` and `ps:ps` are
  opened for one call and closed again. Holding `gsp::Lcd` open can freeze the console when HOME is
  pressed, because the HOME Menu waits for it. Emulators don't show this.
- **Closed lid on the 3DS** (`ctr_wifi_hold` in `source/ctr/system.c`): refusing sleep isn't enough, the
  system still takes the Wi-Fi for StreetPass after a few seconds. `ndm:u` reserves it for us, and we give
  it back before the HOME Menu shows. Emulators don't show this either.
- **`source/ctr/cia.rsf`** lists every system service the installed version may use. When 3DS code
  starts using another one, add it there: the `.3dsx` and emulators work without it, a real console
  doesn't. Never change its `UniqueId`.
- **`__ctru_linear_heap_size`** in `source/ctr/load.c` is small on purpose. By default half the memory of an
  old 3DS goes to the GPU, and photos would not fit into the rest.
- **3DS cameras** (`source/ctr/camera.c`): `OUT1` is the right eye and `OUT2` the left one, although an example of
  libctru draws them the other way round. All calls stay in the camera thread, and it lets go of the cameras while the
  HOME Menu is open. Emulators only show still pictures, so check changes on a console.
- **On 3DS exit** the camera, the picture decoder and the network thread must have stopped before sockets and memory go away.
- **soju history** can have timestamps of whole seconds, so pages overlap and duplicates are removed.
- **TLS 1.3 session tickets** make Mbed TLS return `-0x7B00`. That is not an error.
- **Mbed TLS for the 3DS** is built by `tools/mbedtls-3ds.sh`, because the devkitPro package has no
  TLS 1.3. Keep the version and its checksum in step.

## Ask first

- Adding or upgrading a dependency.
- Changing names in `config.toml` or files on the SD card. Existing cards must keep working, on both
  consoles.
- Committing. Never push, tag, publish or rewrite pushed history unless asked to.

Don't commit built programs (`*.nds`, `*.3dsx`, `*.cia`). Update `README.md`, `docs/configuration.md` and
`config.example.toml` together with the behavior they describe.

## Git History
- Keep the git history as clean as possible. The initial import is a single commit; the rules below apply after it.
- Split work into commits by the kind of change, and don't mix kinds in one commit:
  - Refactoring: changes the structure of the code without changing behavior. Existing tests should pass with at most mechanical changes, such as renames or updated signatures.
  - Cleanup: removes dead code, unused includes or redundant checks, or fixes style, without changing behavior.
  - Preparation: adds functions, types or parameters that a later commit needs, with their tests, without changing existing behavior.
  - Test coverage: adds tests for existing behavior.
  - Behavior change: a feature or bug fix, with its tests. Make one behavior change per commit.
- If you're unsure whether a change affects behavior, treat it as a behavior change.
- Put refactoring, cleanup, preparation and test coverage commits before the behavior change they support. The behavior change commit should then be small, and its test diff should show exactly which expectations changed.
- Start the subject line with `Refactor:`, `Cleanup:`, `Prep:` or `Test:` for those kinds of commit. Behavior changes get no prefix.
- Put unrelated cleanup you notice along the way in its own commit, or leave it out. Don't fold it into a feature commit.
- Don't reformat code you haven't otherwise changed.
- If you don't commit yourself, hand the work over in the same order, one commit's worth at a time.
- Avoid unnecessary churn, including changing the same code multiple times in a branch when a cleaner edit is possible.
- Prefer changes that read like a clean transformation from the original state to the desired result.
- When creating a series of commits, keep each commit coherent, buildable, and with the relevant tests passing when practical.
- When asked to write commit messages, explain why the change was made in the context of a feature or bug fix, not just what changed.
