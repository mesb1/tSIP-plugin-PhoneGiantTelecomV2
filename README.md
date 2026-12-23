# tSIP-plugin-PhoneGiantTelecomV2

**EXPERIMENTAL.** Call signalling is a port of the handset-tested v1 plugin (same USB protocol, verified on a GE 28300).
The parts specific to plugin interface v2 (call state from `call_state` events, contacts and call logs on the handset) were
so far tested only against a simulated handset / host, not on real hardware.
tSIP plugin (plugin interface v2) for Giant Telecom USB DECT "Skype"
phones: GE 28300 / GE 1878 "SKYLINK 2-in-1 Phone", Thomson RU21878GE5-A ("2-in-1 Phone", Thomson Inc.), USB 0FD1:0004.

This is a variant of `tSIP-plugin-PhoneGiantTelecom` (phone plugin interface v1). Both use the same USB protocol;
see `tSIP-plugin-PhoneGiantTelecom/README.md` for the protocol description and its source. **Use only one of
them at a time**, because both would open the same device.

## Differences from the v1 variant

- **Enabled by default:** the DLL exports `tSipPluginAutoload`, so tSIP enables it the first time it finds it in the
  `phone` directory. If the user disables it later, it stays disabled.
- **Caller name on the handset:** for an incoming call the handset shows, in order of preference:
  1. a name from the tSIP phonebook (`SearchContacts`, exact number match),
  2. `resolvedName` from a name-provider plugin,
  3. the SIP display name (`peerName`),
  4. the number (user part of the peer URI).

  The handset shows at most 17 characters. Accented Latin letters are transliterated to ASCII (e.g. "Łódź" → "Lodz"),
  Cyrillic is transliterated to Latin by default (e.g. "Иван" → "Ivan"; see `nameEncoding` for UTF-8 / Windows-1251), and other non-ASCII characters become "?".
- **Direct call control** instead of simulated keys:
  - number dialed on handset → `Call` (empty number = redial of last number dialed from handset),
  - answer on handset → `Answer`,
  - hangup on handset → `Hangup` (rejecting an incoming call sends 486 Busy Here),
  - digits during call → `SendDtmf`.
- **Real call state:** a call dialed on the handset is shown as connected only when tSIP reports `ESTABLISHED` (see
  `outgoingConnectOn`), not as soon as it starts. Redial (empty number and nothing selected) uses the last number from tSIP history.
- **Answered outside the handset:** if an incoming call is answered in the tSIP window or by auto-answer, the handset
  stops ringing.
- **Only one call at a time:** the handset follows one tSIP call. Other simultaneous calls are ignored by the handset.
- **Contacts and call logs on the handset (untested on hardware):** the handset's Skype contact list shows the tSIP
  phonebook (`SearchContacts`, up to 200 entries, one entry per number, sorted by name; every entry is shown as a
  SkypeOut contact in both the "online" and "all" lists). The missed / answered / dialed call lists show tSIP call
  history (`GetHistory`, up to 200 entries each). Both lists are reloaded when the handset requests the first page.
  Deleting call log entries on the handset is acknowledged but has no effect, because plugins can't change tSIP
  history. The voicemail list is always empty.

## List protocol (E6 / E7)

Decoded statically from `SKYLINK 2-in-1 Phone Utility.exe`. The handset requests with opcode `0xF8E6`; the PC replies
with `0xF8E7`. Request payload: `[0x20][len][sub][args...]`. Reply payload: `[0x20][number of bytes that follow][sub+1][0][data...]`.

| sub | request args | reply data |
|-----|--------------|------------|
| 0 contacts page | `[filter: 1 online, 0 all][start, LE16][count]` | `[filter][total, LE16][n][n × contact record]` |
| 2 jump to letter | `[filter][lowercase letter][count]` | `[filter][total, LE16][index of first match, LE16][n][records]` (no reply if count = 0) |
| 4 call log page | `[type: 0 missed, 1 answered, 2 dialed][start, LE16][count]` | `[type][total, LE16][n][n × log record]` |
| 6 set own status | | not handled by this plugin |
| 8 delete call log | `[type, 3 = all][index, LE16, 0xFFEE = all]` | `[type]` |
| 10 voicemail list | | not decoded; plugin replies with an empty list (guess) |

- Contact record, 51 bytes: `[0..32]` handle/number (zero-padded), `[33..49]` name (17 bytes), `[50]` status
  (0 offline, 1 online, 2 SkypeMe, 3 away, 4 NA, 5 DND, 6 invisible, 7 SkypeOut).
- Call log record, 57 bytes: contact record + `[51]` month, `[52]` day, `[53]` hour, `[54]` minute, `[55..56]` duration
  (LE16, seconds assumed).
- Replies are limited to 200 bytes per message, so the plugin sends at most 3 records at a time. It assumes the handset
  then requests the next page.

## Protocol notes (verified with v1 on hardware)

- `F8D7` (status, every 2 s) is `status << 4`; "PC available, online" = **0x10**. Bit `0x01` = Skype unavailable, bit
  `0x02` = application exiting - with either set the handset shows "PC unavailable".
- After connecting the plugin sends `F8D7`, `F8E8` (header only) and `F8EA` (time).
- Number dialed on handset: `F8E3` (selected number) + `F8C3` (empty number = use the number from `F8E3`). The plugin
  answers `F8E1`, `F8D2`, `F8D1 0x10 <name>`; the handset sends `F8C5`; "connected" is `F8EC` (not `F8D3`, with which the
  handset stays on "connecting").
- Incoming call: `F8D1 0x16` alone shows the caller but the tested handset does not ring; `F8D1 0x10` + `F8EC` rings it
  (`incomingRingMode = 2`). Answered on handset (`F8C4`): `F8D3`. Ended by the remote party / tSIP: `F8D4` only (verified: the handset acknowledges with `F8C7 <id>`; if the user presses the hangup key it sends `F8C6`, answered with `F8D5`); hangup on handset (`F8C6`): `F8D5`.

### Contact list / call logs answered with one entry

On the tested system tSIP sometimes answered `SearchContacts` / `GetHistory` with only the first entry (1 contact instead of 4,
0 / 1 history entries instead of 13 / 9) and with the full list a moment later. The plugin asks again when an answer is smaller
than the previous one (up to 3 tries, 100 ms apart), uses the largest answer and accepts a smaller one that stays the same.
Every attempt is written to the log (`Giant: SearchContacts: attempt ...`).

## Configuration

The plugin reads `PhoneGiantTelecomV2.cfg`, which sits next to the DLL and is created with defaults on first start.
The `customConf` section has the same fields (names, values and defaults) as in the v1 plugin `PhoneGiantTelecom`, so settings can be copied between them, plus `outgoingConnectOn`, `nameEncoding` and `lists`, which exist only here. Restart the plugin after editing.

| Field | Default | Meaning |
|---|---|---|
| `vid`, `pid` | 4049, 4 | USB VID/PID (0x0FD1:0x0004) |
| `userStatus` | 1 | Skype status shown on handset (1 = online) |
| `logPackets` | false | log every message (enable and attach the log when reporting problems) |
| `statusInterval` | 2000 | F8D7 period [ms] |
| `statusBit0`, `statusBit1` | false | set 0x01 / 0x02 in F8D7 (both make the handset show "PC unavailable") |
| `statusOverride` | -1 | 0..255: send this raw F8D7 byte |
| `sendVersion` | true | send F8E8 once after connecting |
| `notifyOutgoing` | true | calls started in tSIP: F8D1 0x10 + F8EC (the handset rings, so the call can be taken over) |
| `outgoingConnectEC` | true | F8EC (vendor app) instead of F8D3 as "connected" for a call dialed on handset |
| `outgoingConnectDelay` | 0 | extra delay [ms] before "connected" |
| `incomingRingMode` | 2 | 0 = F8D1 0x16 only; 1 = + F8E5 0x22 (no ring); **2 = F8D1 0x10 + F8EC (rings)**; 3 = F8D1 0x16 + F8EC (untested) |
| `answeredInTsipConnected` | true | incoming call answered in tSIP window: F8D3 (otherwise the call is ended on handset) |
| `outgoingConnectOn` | 2 | **new in v2.** When a call dialed on handset is reported as connected: 0 = as soon as tSIP starts it (v1 behavior), 1 = on RINGING / PROGRESS / ESTABLISHED, **2 = on ESTABLISHED (answer)** |
| `remoteEndMode` | 0 | Call ended by the remote party / caller gave up / ended in tSIP (same field and numbering as in the v1 plugin): **0 = `F8D4` only** (vendor application; `F8D5` is sent when the handset answers with `F8C6`), 1 = `F8D4` + `F8D5` at once (handset stayed in "Net In Use"), 2 = `F8D5` only |
| `unixHidraw` | 0 | Wine only: 0 = off, 1 = use Unix `/dev/hidrawN` directly when the Windows HID API cannot open the device, 2 = use only this method. See "Running under Wine" |
| `unixHidrawDevice` | "" | Wine only: Unix node such as `/dev/hidraw0`; empty = find it by VID/PID in `/sys/class/hidraw` |
| `nameEncoding` | 0 | **new in v2.** Encoding of names shown on handset: 0 = ASCII (Cyrillic transliterated), 1 = UTF-8 (what the vendor application sends), 2 = Windows-1251. Which one works depends on the **menu language selected on the handset** (see below) |
| `lists` | true | **new in v2.** Serve contacts / call logs requested by handset (F8E6 -> F8E7); `false` ignores these requests like v1 |

### Names with non-ASCII characters (GE 28300, tested)

The font of the handset depends on the language selected in its menu; the plugin cannot read that setting
(the service message `F8E9` is identical in every session), so `nameEncoding` has to be chosen by the user:

| Handset menu language | `nameEncoding` | Result |
|---|---|---|
| any | 0 | Cyrillic transliterated to Latin (always readable) |
| English | 1 (UTF-8) | mojibake (bytes shown as Latin-1 characters) |
| English | 2 (Windows-1251) | mojibake - the font has no Cyrillic |
| Russian | 1 (UTF-8) | mojibake (UTF-8 bytes read as Windows-1251; the vendor application sends UTF-8, so it behaves the same) |
| Russian | 2 (Windows-1251) | **correct Cyrillic** (lower case letters are drawn as capitals) |

So: Russian menu -> `"nameEncoding": 2`, any other menu language -> leave `0`.

## Running under Wine

The handset appears in Wine as HID device `\\?\hid#vid_0fd1&pid_0004&mi_03#...`. Its USB serial number string is garbage and winebus.sys puts it
into the device instance ID, so `CreateFile` on that path can fail with error 123 (ERROR_INVALID_NAME). The plugin uses the wide-character
HID API, logs what it enumerated (`Giant: HID enumeration:`) and, with `"unixHidraw": 1`, opens `/dev/hidrawN` directly through Wine's
`\\?\unix\` path prefix (the node is found by VID/PID in `/sys/class/hidraw` unless `unixHidrawDevice` is set). The user running Wine needs read/write
access to the node. This part is taken from the v1 plugin and is experimental.

## Building

`make` (Linux, mingw-w64 i686 cross-compiler) or `mingw32-make CROSS=` from MSYS2 mingw32. The tSIP source tree, with
`tSIP/tSIP/phone/tSIP_plugin_v2.h`, is expected in `../tSIP`. Output: `bin/Release/PhoneGiantTelecomV2.dll`; copy it
to tSIP's `phone` directory.
