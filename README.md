# Kingfisher

An IRC client for the Nintendo DS, DSi and 3DS, in the spirit of [Halloy](https://halloy.chat),
made to sit behind a modern bouncer such as [soju](https://soju.im).

Nintendo 3DS, 800 pixel mode:

![Kingfisher on the 3DS](docs/screenshot-3ds.png)

Nintendo DS:

![Kingfisher on the DS](docs/screenshot.png)

## What it does

- **soju networks**: one login, and every network of the bouncer shows up in the sidebar
  (`soju.im/bouncer-networks`), including ones added or removed while connected.
- **History**: missed messages are fetched on demand (`chathistory`). Scroll up for more.
- **Synced read state**: reading on the DS clears unread on your other clients, and the other
  way round (`read-marker`), with a "new" line where you left off.
- IRCv3: SASL PLAIN, server-time, echo-message, batch, multiline, message-tags, typing,
  replies, reactions, redaction, away-notify, extended-join, multi-prefix, no-implicit-names,
  standard replies, setname, chghost, invite-notify, account-notify.
- TLS 1.2 and 1.3 with certificate checks against Mozilla's root list. Self-signed
  bouncers: compare the fingerprint once and it is remembered.
- Touch keyboard with completion of names, commands and channels, coloured nicknames, mIRC
  formatting, highlights with sound, three themes, two font sizes, Latin/Greek/Cyrillic text.
- Channel list: browse a network's channels by number of users, read their topics, search and join.
- Topics that are too long for the header scroll back and forth.
- Battery level next to the clock on the DSi and 3DS. The original DS only knows "low", so there it
  shows up only then.
- Tells you when a new version is out, and installs it on the 3DS.
- Receives files that people send you with DCC (3DS only).
- Shows pictures, GIFs and 3D photos, and shares your own over soju (3DS only).
- Closing the lid turns the screens off but stays connected. On the 3DS the notification light then
  shows that someone mentioned you or wrote to you.
- On the 3DS: the 800 pixel wide mode of the top screen, with the buffer list, the conversation
  and the user list side by side.

## Nintendo 3DS

1. Pick one, both need a console with custom firmware such as Luma3DS:
   - `kingfisher.cia`: install it with FBI or a similar installer. It then has its own place on the
     HOME Menu.
   - `kingfisher.3dsx`: copy it to `/3ds/` on the SD card and start it from the Homebrew Launcher.

   They share the same settings, so you can switch between them.
2. Choose **Menu > Add a server**, or save your config as `/3ds/kingfisher/config.toml`. The file
   from the DS works as it is; its `[wifi]` part is ignored.

Wi-Fi comes from the console's own Internet Settings, hidden and WPA2 networks included.

| | Top screen |
|---|---|
| New 3DS, New 3DS XL, New 2DS XL, 3DS, 3DS XL | 800 or 400 pixels |
| 2DS (the original, flat one) | 400 pixels; its screen has no wide mode |

The menu switches the 800 pixel mode, the two side panels and the text size. In 400 pixel mode
the user list only appears with small text, where there is room for it.

**Menu > 3D interface** puts the parts of the top screen at different depths: the lists lie behind the conversation,
while mentions, pictures and what you pick stand out. The 3D slider sets how much. With it all the way down everything
is flat again, and 800 pixels wide if that is on. Off at first, and not possible on either 2DS.

The controls are those below, plus on New consoles ZR (next unread), ZL (users) and the C-stick
(scroll faster). The HOME button leaves. While the lid is closed the console stays awake for the
connection, so it uses more battery than in sleep mode. StreetPass and SpotPass pause while
Kingfisher is on screen.

## Nintendo DS and DSi

1. Copy `kingfisher.nds` to the SD card of your flashcart or DSi (start it with
   TWiLight Menu++ or another homebrew loader).
2. Start it and choose **Menu > Add a server**, or fill in `config.example.toml` on a PC and save
   it as `data/kingfisher/config.toml` on the card.

### Wi-Fi

| Console | Networks it can join |
|---|---|
| DS, DS Lite | Open and WEP only. This is a hardware limit. |
| DSi | Open, WEP and WPA2 |

Kingfisher uses the networks saved in the console's settings. Others can be picked under
**Menu > Wi-Fi networks**. For a DS Lite, a guest network or phone hotspot without a password
works; the IRC connection itself is still protected by TLS.

Hidden networks work too: they are listed as `(hidden)`, and Kingfisher asks for the name. Names
saved on the console or in the config are tried on hidden networks automatically. Only 2.4 GHz
networks are visible to these consoles.

If something does not connect, **Menu > Diagnostics** shows the card, the mode and every network
in range.

Set the console's clock: certificates are only valid within their dates. The time zone is worked
out automatically with one request to `pool.ntp.org`.

## Controls

| | |
|---|---|
| Up / Down | Scroll the conversation |
| L / R | Previous / next buffer |
| Select | Next unread buffer, mentions first |
| X | Buffer list |
| Y | Complete the name; user list if nothing is typed |
| Start | Menu |
| A / B | Send / delete (hold to keep deleting) |
| A on an empty line | Pick something in the conversation, see below |
| L + B, or Shift, then Clear (touch) | Delete the whole line. Left brings it back |
| Shift (touch) | One capital letter; hold it for a second for caps lock |
| Left / Right | Move the cursor. On an empty line: earlier inputs, until you change one or tap into it |
| L + Up / Down | Earlier inputs, also when something is typed |
| L + R + Start + Select | Back to the loader (DS; HOME on the 3DS) |

Picking: press A on an empty line and a message is marked. Up / Down go to other messages, Left / Right to the
name, the links and the channels in it. A puts the text or link into the input line, mentions the name, or opens
the channel; Y on a name starts a private chat; B goes back. What you copied stays in the input line when you
change to another buffer, so you can send it there.

Pictures (3DS): press Y on a link and it opens on the top screen. It has to lead straight to a JPEG, PNG or GIF, not
to a web page. A or L / R zoom, the D-pad, Circle Pad or stylus move it, B closes it. GIFs play up to about 640 x 480;
of larger ones you see the first frame. Y changes the colour behind transparent pictures. Nothing is loaded until you
ask, because whoever keeps the picture sees your IP address. X saves it as it was sent, in `3ds/kingfisher/pictures` on the SD card.

3D photos (`.mpo`, as the camera of the 3DS takes them) show in 3D on every 3DS that can, others show them flat. Left /
Right changes the 3D focus. The 800 pixel mode pauses meanwhile, since the screen can only do one or the other.

Taking photos (3DS): **Menu > Take a photo**. A, L or R takes it, Y changes between the outer and the inner cameras, X
turns 3D on or off. Each photo is saved in `3ds/kingfisher/pictures` on the SD card, and then A can send it as below. Our
photos hold neither the number of your console nor where you are; the name of the file has the date and time.

Sharing pictures (3DS): **Menu > Share a picture** goes through the photos on the SD card, newest first. A sends one to
your server or bouncer and puts the link into the input line. It has to take files: with soju, set `file-upload` and an
HTTP listener. Anyone with the link can see the picture. A 3D photo is flat for people with other programs.
Screenshots from the Rosalina menu of Luma3DS are there too (Up and Down change the folder); they are sent as PNG, which is
far smaller than their BMP. The number
of your console, which the camera hides in each photo, is blanked before sending; the rest, such as the date, stays.

Previews (3DS): **Menu > Picture previews** shows small ones right in the conversation. It is off at first, because
then anyone who posts a picture can find out your IP address. Only links that end in `.jpg`, `.jpeg`, `.png`, `.gif`
or `.mpo` are tried, up to 3 MB, when they come on screen, and never anything in your home network but your own bouncer's files. `config.toml` can
[limit them to some channels](docs/configuration.md#preview).

Channel list: **Buffers > Browse**, or `/list`. The first tap on a channel shows its topic, the second one
joins it. Big networks have thousands of channels, so only the busiest are shown (300 on the DS, 2000 on
the 3DS); **Search** or `/list word` finds the small ones too.
Networks limit how often they send their list, so a search can wait up to half a minute; an empty search
brings the full list back at once, and a second one loads it again.

Private chats: with soju, everyone you wrote with in the last week is listed at the start. One that you
closed stays closed until something new arrives.

Files (3DS): when someone sends you one with DCC, you are asked first. It is saved in
`sd:/3ds/kingfisher/downloads`. `/dcc` shows how far it is, `/dcc cancel` stops it. The file comes directly from
the sender, unencrypted, and the sender sees your IP address.

Updates: **Menu > Updates**. On the 3DS it downloads and installs a newer version, both of the `.cia` and of
the `.3dsx`, after you agree. Releases are signed, and anything else is refused. On the DS and DSi it only
tells you, because where the ROM lies depends on the flashcard.

Commands: `/join /part /msg /query /me /nick /topic /list /names /whois /away /back /kick /invite
/mode /notice /close /clear /connect /disconnect /bouncer /raw /help`. `/bouncer` talks to soju's
BouncerServ. Anything unknown is sent to the server as is.

## Files in `data/kingfisher/` (3DS: `/3ds/kingfisher/`)

| File | |
|---|---|
| `config.toml` | Your settings; [all options](docs/configuration.md). Passwords are stored in plain text. |
| `state.toml` | Settings changed in the menu; wins over `config.toml`. Delete to reset. |
| `trusted.txt` | Certificates you accepted by hand |
| `ca.pem` | Optional: your own certificate authority |
| `zone.txt` | Last known UTC offset in minutes |

## Building

### With the dev container

The easiest way, with nothing to install but [Docker](https://docs.docker.com/get-docker/) and VS Code
with its Dev Containers extension. Open the folder, choose **Reopen in Container**, then:

- **Ctrl+Shift+B** builds everything: `kingfisher.nds`, `kingfisher.3dsx` and `kingfisher.cia`.
- **Terminal > Run Task** has each build on its own, the unit tests and a clean-up.

The first start downloads both toolchains, a gigabyte or more. Without VS Code:

```bash
docker build -t kingfisher-dev .devcontainer
docker run --rm -it -v "$PWD:/work" -w /work kingfisher-dev bash
```

To install the toolchains yourself instead, read on.

### DS

Built with [BlocksDS](https://blocksds.skylyrac.net) 2.1.0, GCC and Mbed TLS 3.6. After installing
the [Wonderful Toolchain](https://wonderful.asie.pl/wiki/doku.php?id=getting_started) (on Windows,
use its "Wonderful Toolchain Shell"):

```bash
wf-pacman -Syu wf-tools
wf-config repo enable blocksds
wf-pacman -Syu
wf-pacman -S blocksds-toolchain blocksds-mbedtls
make
```

### 3DS

Install [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the `3ds-dev` group, then:

```bash
make -f Makefile.3ds
```

For `kingfisher.cia`, also put
[makerom 0.18.4](https://github.com/3DSGuy/Project_CTR/releases/tag/makerom-v0.18.4) on the `PATH`
(0.19.0 writes wrong version numbers, so the build refuses it):

```bash
make -f Makefile.3ds cia
```

The first build also downloads and builds Mbed TLS 3.6.4 (`tools/mbedtls-3ds.sh`, needs curl),
because the packaged version is too old for TLS 1.3.

See [docs/releasing.md](docs/releasing.md) for making a release that consoles can install.

### Tests and layout

`make check` runs the tests of the portable part and needs a normal GCC on the PC.

| | |
|---|---|
| `source/core/` | Protocol, buffers, config. Knows nothing about the consoles. |
| `source/ui/`, `source/net/` | Touch screen, conversation view, themes; sockets and TLS. Shared by both. |
| `source/nds/` | DS: Wi-Fi, drawing, top screen, input |
| `source/ctr/` | 3DS: the same, and the fonts for the wide mode |
| `arm7/` | BlocksDS' default ARM7 program plus a Wi-Fi keep-awake |
| `assets/`, `tools/` | Fonts, pictures and root certificates, and the scripts that make them |
| `tests/` | Unit tests, and `test_live.c`, which drives the client against a real soju |

The 3DS icon and HOME Menu banner come from one voxel model: change `tools/mkbird.py` and run it
(needs Pillow). To refresh the root certificates: `python3 tools/mkcerts.py assets/roots.bin cacert.pem` with the
bundle from <https://curl.se/docs/caextract.html>.

## Limits

- DS: seven connections at a time (one for soju itself and one per network); 3DS: 24. Networks beyond
  that stay listed; `/disconnect` one and `/connect` another.
- No Chinese, Japanese, Korean, Arabic or Hebrew glyphs; common emoji become `:shortcodes:`.
- The touch keyboard types ASCII only.
- DCC: receiving only, one file at a time, no resuming, and no passive (reverse) offers.

## Licence

MIT, see `LICENSE`. The programs also contain BlocksDS/libnds and DSWiFi (Zlib, MIT and others), lwIP
and picolibc (BSD), Mbed TLS (Apache-2.0), libctru (Zlib), stb_image and stb_image_write (MIT; 3DS only), the public domain X11 "misc-fixed" fonts, bitmaps
of the Iosevka font (OFL 1.1, see `docs/Iosevka-LICENSE.md`; 3DS only), and Mozilla's
root certificates (MPL-2.0). The default colours follow the Ferra theme. Not affiliated with
Halloy, soju or Nintendo.

The call in the HOME Menu banner is a common kingfisher recorded by Sebastien Wilmet, public domain (CC0):
[xeno-canto XC761008](https://xeno-canto.org/761008).

The photo on the credits page is Kitten, much missed.
