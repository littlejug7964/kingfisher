# Configuration

Settings live in `config.toml` on the SD card: `/data/kingfisher/` on the DS and DSi,
`/3ds/kingfisher/` on the 3DS. The same file works on all of them. Everything is optional, and
[`config.example.toml`](../config.example.toml) is a good start.

- Changes are read at the next start.
- **The menu wins.** What you change in the menu is saved in `state.toml`, which overrides
  `config.toml`. If an edit seems to do nothing, delete `state.toml`.
- The first line that cannot be read is reported at start-up, with its number.
- Passwords are stored in plain text.

## Top level

These go before the first `[section]`.

| Option | Default | |
|---|---|---|
| `theme` | `"ferra"` | `"ferra"`, `"midnight"` or `"paper"` (light) |

## `[buffer]`

| Option | Default | |
|---|---|---|
| `font` | `"normal"` | `"normal"` or `"small"` |
| `timestamps` | `true` | Show the time of messages |
| `show_joins` | `true` | Show joins and parts |
| `scroll_topic` | `true` | Move topics that are too long for the header back and forth |
| `highlights` | none | More words that count as a mention, such as `["ds", "homebrew"]`. Your nickname always does. |
| `send_typing` | `false` | Tell others while you are typing |
| `utc_offset` | `"auto"` | Or a fixed one, such as `"+13:00"` |
| `wide` | `true` | 3DS: 800 pixel mode of the top screen. No effect on the original 2DS. |
| `interface_3d` | `false` | 3DS: show the top screen in 3D while the 3D slider is up, in 400 pixel mode. No effect on either 2DS. |
| `sidebar` | `true` | 3DS: buffer list on the top screen |
| `nicklist` | `true` | 3DS: user list on the top screen, where there is room |

## `[notifications]`

| Option | Default | |
|---|---|---|
| `sound` | `true` | Beep on mentions and private messages |
| `open_chat` | `false` | Also when they arrive in the conversation you are looking at |
| `led` | `"yellow"` | 3DS: colour in which the notification light pulses when they arrive while the lid is closed, until you open it. `"off"`, `"yellow"`, `"green"` or `"blue"`. The system uses green for StreetPass and blue for SpotPass. |

## `[preview]`

3DS only.

| Option | Default | |
|---|---|---|
| `images` | `false` | Show pictures that people link to in the conversation. They load by themselves when they come on screen, so whoever keeps them, and with that anyone who posts one, can find out your IP address. |
| `channels` | everywhere | Only in these channels and private chats, such as `["#retro", "alice"]`, on every network. An empty list means nowhere. |

## `[updates]`

| Option | Default | |
|---|---|---|
| `check` | `true` | Ask GitHub once per start whether there is a newer version. **Menu > Updates** asks at any time. |

## `[wifi]`

DS and DSi only. Without it, the networks saved on the console are used.

| Option | Default | |
|---|---|---|
| `ssid` | none | Network name, hidden ones included |
| `password` | none | Leave empty for an open network |

## `[colors]`

Replaces single colours of the theme, written as `"#rrggbb"`: `background`, `surface`, `text`, `dim`,
`accent`, `highlight`, `error`, `border`, `button`, `timestamp`, `action`, `url`.

## `[servers.NAME]`

One section per server. A soju bouncer needs only one; its networks appear by themselves.

| Option | Default | |
|---|---|---|
| `server` | required | Address |
| `port` | `6697`, without TLS `6667` | |
| `use_tls` | `true` | |
| `nickname` | `"dsuser"` | |
| `username` | SASL user name, else the nickname | |
| `realname` | the nickname | |
| `password` | none | Server password, for example for ZNC. For soju use SASL, below. |
| `channels` | none | Channels to join, such as `["#halloy", "#libera"]`. Not used with soju. |
| `on_connect` | none | Commands to run, such as `["/msg someone hello"]`. Not used with soju. |
| `autoconnect` | `true` | Connect at start-up |
| `chathistory` | `true` | Fetch history and share read markers, where the server can |
| `dangerously_accept_invalid_certs` | `false` | Turns off certificate checks. Accepting the fingerprint when asked is safer. |

### `[servers.NAME.sasl.plain]`

| Option | |
|---|---|
| `username` | Account name. For soju, your bouncer user. |
| `password` | |
