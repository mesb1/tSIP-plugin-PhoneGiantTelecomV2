# tSIP-plugin-PhoneGiantTelecomV2

**EXPERIMENTAL, untested with real hardware.**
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
  and other non-ASCII characters become "?".
- **Direct call control** instead of simulated keys:
  - number dialed on handset → `Call` (empty number = redial of last number dialed from handset),
  - answer on handset → `Answer`,
  - hangup on handset → `Hangup` (rejecting an incoming call sends 486 Busy Here),
  - digits during call → `SendDtmf`.
- **Real call state:** a call dialed on the handset is shown as connected only when tSIP reports `ESTABLISHED`, not as
  soon as it starts.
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

## Configuration

The plugin reads `PhoneGiantTelecomV2.cfg`, which sits next to the DLL and is created with defaults on first start.
The `customConf` section is the same as in the v1 variant: `vid`, `pid`, `userStatus`, `logPackets` and
`statusInterval`. Restart the plugin after editing it.

## Building

`make` (Linux, mingw-w64 i686 cross-compiler) or `mingw32-make CROSS=` from MSYS2 mingw32. The tSIP source tree, with
`tSIP/tSIP/phone/tSIP_plugin_v2.h`, is expected in `../tSIP`. Output: `bin/Release/PhoneGiantTelecomV2.dll`; copy it
to tSIP's `phone` directory.
