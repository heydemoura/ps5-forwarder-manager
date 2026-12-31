# Verification status

This records what was verified for the Forwarder Manager and the one
step that needs the owner's SteamGridDB API key.

## ProsperoEden library integration (2026-10-21)

Console: `192.168.0.190`, firmware 12.20 (`0x12200005`), elfldr on TCP 9021,
FTP on TCP 2121 and ShadowMountPlus folder deployment. Tested the integration
on top of `5134ef0`, using the development input harness to drive the real UI.

- With `game_files` absent, the game picker listed the console's ten games
  under `/data/prosperoeden/roms`, using the cached names and TGA covers in
  `/data/prosperoeden/covers`. Selecting a game and generating a tile imported
  its cached name, encoded a valid 512x512 PNG icon and saved its relative
  filename as `--rom`.
- Temporarily set `game_files` to an isolated fixture directory. Reopening
  the picker used that location immediately and listed its two nested games,
  with relative paths under their names. Named update/DLC siblings and files
  under `mods/` were excluded. The cached name and cover were still read from
  `/data/prosperoeden/covers`, rather than the configured game files folder.
- Generated the nested game's tile through the UI. Its saved arguments were
  `--rom`, `Nested Game/Game.nsp`, `--exit-after-game`; its name matched the
  cache and its icon was a valid 512x512 PNG.
- Reopened that tile, chose the file-browser fallback (which started in the
  configured `roms/`) and selected a file outside that folder. Saving retained
  the file's full path, the exit flag, and the tile's existing name and icon.

Restored ProsperoEden's config byte for byte, removed the temporary tiles,
cached metadata and fixtures, and closed the manager. Real game startup in
ProsperoEden was not exercised. The default library check used real installed
ROMs; the configured-location check used small path-test fixtures.

Host validation: `make test` passed, with the existing libatrac9 sanitizer
diagnostics and the MP4/AAC test skipped because host FAAD2 is unavailable.
The new library tests check config fallbacks, relative paths, filename-based
add-on filtering, cover hashes, TGA-to-PNG conversion and forwarder write/read.
Image conversion is checked under ASan; the library is checked under ASan and
UBSan. Portable lint, focused static analysis of the new library, the PS5 build,
and the clean-room runtime digest check passed. Full `make lint` still stops
on existing include-path and vendored audio-code diagnostics.

## Issue #26 on the test console (2026-10-21)

Console: `192.168.0.190`, firmware 12.20 (`kernel_get_fw_version()` returned
`0x12200005`), elfldr on TCP 9021, FTP on TCP 2121, ShadowMountPlus folder
deployment. Tested the issue #26 patch rebased onto `5134ef0`.

- Built and deployed `PPSA99930`. FTP exposed the deployed executable as an
  ELF; all its loadable (`PT_LOAD`) segments match `build/eboot.elf` byte for
  byte.
- Launched the installed app through `sceSystemServiceLaunchApp`. The bundled
  Lapy helper elevated it successfully (`status=ok path=helper`), and it
  rendered the home screen (`first-swap ok`, `ready splash_hidden=1`).
- Drove the real edit screen and file picker using the development input
  harness. Picking `/data/000-issue26-test/roms/Nested Game/Game.nsp` displayed
  `Nested Game/Game.nsp`; saving wrote that exact value after `--rom` in the
  tile's `forwarder.json`.
- Reopened the tile and picked `/data/000-issue26-test/Outside Game.nsp`.
  The edit screen and saved `--rom` value retained the full path. Both saves
  preserved `--exit-after-game`.

The ROMs were small path-test fixtures. This verifies the manager's picker,
editing and generated arguments on hardware; starting a real game in
ProsperoEden was not tested. Temporary fixtures and the test tile were removed
after testing.

## Verified on the console (192.168.0.77, firmware 12.20)

- **Kit-based OpenGL build** deploys over FTP, launches, and renders at a
  steady 60 fps (`[FWD] frames=600 mean=~16.67ms`).
- **Lapy launch-time elevation**: the app asks ArkSama's PS5-Lapy-JB-Daemon
  for `/data` access at startup and proves a write/read/list
  (`[FWD] elevation status=ok path=daemon`), then relocates its app root.
- **Debug-log listener** on TCP 3232 (klogsrv) captured every run.
- **Create through the real UI**: scripted input drove Triangle -> New, typed
  the name into the on-screen keyboard prompt, opened the file-picker (kit
  file-manager design: breadcrumb + per-kind icons) and picked a ROM, opened
  the art chooser and encoded a 512x512 icon, and pressed Generate
  (`[FWD] ui-generate title=PPSA99583 ...`). ShadowMountPlus registered it and
  launching the tile forwarded `--rom game.nsp` to PPSA99008 via
  ps5-app-launcher.
- **Edit through the real UI**: opened an existing forwarder, changed its name
  via the prompt, saved; `param.json` titleName updated, icon preserved.

## Theme-music conversion on the console (firmware 14.10, ShadowMountPlus)

- FLAC, M4A, MP3, Ogg Vorbis and WAV files of 95 s, picked in the file browser,
  were each cut to 85 s, converted and played by the live preview.
- After streaming nine songs from YouTube in a row, the last one was converted
  in 3.1 s (2,040,488 bytes, 85 s). The app's heap peaked at 83 MB of its
  134 MB in the whole session, with no failed allocation.
- A forwarder saved with a converted song plays it in the PS5 menu.

## Verified off-console (host + live endpoints)

- **Forwarder format**: generated `param.json` is byte-equal to the site's
  template; `forwarder.json` matches `{target,args}`; DDS background is
  8294548 bytes (same as the console's), icon a valid 512x512 PNG.
- **Non-AT9 audio conversion** (done by the app, with no service): the encoder's
  files are byte for byte those of psgfx's, for 85 s at 192 kb/s and for 10 s at
  72, 96, 120, 144, 168 and 192 kb/s. Six clips found through the YouTube search
  came out as 48 kHz stereo ATRAC9 that FFmpeg decodes, at -28.0 LUFS.
- **SteamGridDB client, live API**: the real `steamgriddb.cpp` + `json.cpp`
  ran against `https://www.steamgriddb.com/api/v2` and correctly handled the
  responses (request built, `Authorization: Bearer` sent, success/errors
  envelope parsed). On-device the search reached the live server from the
  elevated app (real HTTP 401 for an invalid key, no transport/TLS error).
- **SteamGridDB success path**: the identical client + image code ran
  search -> games, grids -> assets, download, and 512x512 icon encode against
  a server serving the documented SteamGridDB response shapes (used because no
  valid key was available; the server required the bearer header).

## SteamGridDB authenticated flow — DONE (verified with the owner's key, 2026-10-08)

Run with the owner's real SteamGridDB API key (not stored in this repo):

- Host, real client code: search "Hollow Knight" -> 10 games (top #7545),
  assets -> 41 grids, CDN download 1,098,215 bytes, encoded to a valid
  512x512 PNG icon. ("ALL OK")
- On the console through the UI: key entered in Settings (len 32) ->
  `[FWD] sgdb job=1 ok=1` / `games=10` -> `job=2 ok=1` -> `job=3 ok=1` /
  `thumbs=41` (grid rendered) -> `job=4 ok=1` (full image downloaded), all
  from the elevated app at 60 fps with no crash, against the live API.

### Reproduce it yourself

A successful authenticated response from the real SteamGridDB API needs a key
tied to a Steam account (steamgriddb.com/profile/preferences/api). None is
stored on the console or this machine, and it cannot be obtained without a
Steam login. Two ways to complete it:

1. On a host with this repo and libcurl:

   ```
   # build once (Homebrew curl shown; any libcurl dev headers work)
   clang++ -std=c++20 -I. -Isrc -I<curl-include> \
     tools/sgdb_check.cpp src/net/steamgriddb.cpp src/core/json.cpp \
     src/fwd/image.cpp tools/net_host.cpp -L<curl-lib> -lcurl -o sgdb_check
   ./sgdb_check <YOUR_KEY> "Celeste"
   # prints the games found, grids, download size, and the encoded 512x512 icon
   ```

2. On the console: launch the app, open Settings, enter your key, create a
   forwarder, choose the tile icon, pick "Search SteamGridDB", type a game.
   The search, thumbnail grid, and icon download run on-device.

`tools/sgdb_check.cpp` and `tools/net_host.cpp` are the host harness used for
verification (the real client code with a host libcurl transport).
