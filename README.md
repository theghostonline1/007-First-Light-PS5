# 007 First Light PS5 Online

[![Buy Me a Coffee](https://img.shields.io/badge/Buy_Me_a_Coffee-Support_this_project-8466FF?style=for-the-badge&logo=buymeacoffee&logoColor=white)](https://buymeacoffee.com/theghostonline) [![Ko-fi](https://img.shields.io/badge/Ko--fi-8466FF?style=for-the-badge&logo=kofi&logoColor=white)](https://ko-fi.com/theghostonline) [![Discord](https://img.shields.io/badge/Discord-%23007--first--light-8466FF?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/zsVvzh3SBm)

007 First Light (`PPSA11386`) online on a jailbroken PS5, with no IOI servers
involved and no PC needed. One payload does everything on the console, so the
online features and TacSim work.

## What works

Tested on a PS5 on firmware 13.60 with game version 01.018.000:

- Connects online
- TacSim menus load: escalations with their tiers, operations and activities
- Finishing TacSim missions: tier unlocks, scores, XP and Intel rewards
- Challenges, Intel shop and inventory
- Leaderboards, with your best score ranked in
- Runs with the PC switched off

New in 0.5.0. The server and the app run on a PS5 on firmware 14.23, and the server passes its tests there. Nobody has
played the game with it yet:

- **Newer game versions, up to 01.026.000.** When the server meets a dump it doesn't know, it works out the patch
  for it from the dump's own `eboot.bin`. On the two versions I have dumps of (01.000.000 and 01.018.000) it finds
  exactly what I had worked out by hand. I don't have a dump of a newer one, so there it's untested.
- **What the game added in 1.3.2, 1.4.0 and 1.4.1**, only shown to game versions that have it: Double or Die,
  the You Only Live Once campaign, the G2 Glasses, the Missile Pen and its upgrades, the new weapons and outfits,
  and ranks up to 20. Outfits and weapons that IOI gave away through Twitch drops, friend invites or an
  IOI Account are in your inventory from the start.
- **Firmware 14.00 to 14.42.** The server file of 0.4.x doesn't start there. 14.23 is the one I tested.

## How it works

```
007 First Light  ->  bond-server payload (on the PS5)
```

The payload patches the running game in memory so it talks to `127.0.0.1`
instead of IOI, keeps the PSN checks happy offline, and answers every request
itself. The game content it serves is built in. Nothing on disk is changed.

## Requirements

- A jailbroken PS5 that loads payloads (tested with Payload Manager 0.6.1 on 13.60)
- 007 First Light `PPSA11386`, version 01.018.000. A dump of a newer version, up to
  01.026.000, should work too but nobody has tried it yet. The 01.000.000 disc version
  stays offline, the game only goes online from the update on.
- The game's official 01.026.000 package needs firmware 14.40. Below that it has to be a dump that runs on
  your firmware.

## Install

Grab `007-First-Light-PS5-PPSA99494.zip` and `bond-server-0.5.0.elf` from the
[latest release](https://github.com/theghostonline1/007-First-Light-PS5/releases/latest).

1. **Install the app.** Unzip `007-First-Light-PS5-PPSA99494.zip` into `/data/homebrew` and
   mount it like your other folder apps. It shows up in the Media tab as 007 First Light Online.
2. **Add the .elf to Payload Manager.** Upload it in Payload Manager's web page (it goes to
   `local/bond-server`).
3. **Open the app and press Start the server.** Turn on Start with the console in Settings
   and it's there after every reboot.
4. **Start the game.** Press Start the game in the app, or start 007 First Light yourself once
   the app says Ready for the game. Press X on the title screen and it connects online.

The app is a Media app, so it opens over the game without closing it. It shows what the server sees, and Report sends me the logs when something's wrong.

No Payload Manager? Load `bond-server-0.5.0.elf` with any loader (elfldr on port 9021 works)
before you start the game.

## Coming from the computer backend

Your progress from 0.2.0 is in the backend folder on your computer, in
`userdata/octopussy.db`. To bring it over:

1. Run `python3 tools/import_backend.py <backend folder>/userdata/octopussy.db`
   (from the source zip). It writes `profiles.json`.
2. Copy that to the PS5 as `/data/bond-server/profiles.json`, then load the
   payload again.
3. Delete `/data/bond-server/config.ini` on the PS5, or take the
   `upstream = ...` line out of it. With that line it still uses the computer.

## Using it

Your progress is saved on the PS5 in `/data/bond-server/profiles.json`. Keep
that file when you update.

## Troubleshooting

- Open the app. The Server tab names what's wrong, and Report sends everything I need to fix
  it. Status is at [theghostonline.dev/srv](https://theghostonline.dev/srv).
- `http://<ps5-ip>:8007/healthz` shows the payload version and the game's
  online state (40 is connected).
- "Content update required" in game means the console is running the 01.000.000
  disc version, not the update.
- Payload log: `/data/bond-server/server.log` on the PS5.
- Still stuck? [Open an issue](https://github.com/theghostonline1/007-First-Light-PS5/issues)
  with your firmware and game version.

## Other firmware and game versions

Each 007 First Light build needs its own patch table. 01.018.000's is built in. For any other version the server
reads the `eboot.bin` of the dump, works the table out (about a second) and keeps it in
`/data/bond-server/builds.json`. The app's Server tab then shows the version as "set up by the server".

It only patches when it finds every place it needs. If it can't, it leaves the game alone and says why:

- "encrypted (an installed package, not a dump)": the game is installed from a package, so its `eboot.bin` can't
  be read. It needs a dump, a folder or image with a decrypted `eboot.bin`.
- Anything else: send a report from the app, or send me the decrypted `eboot.bin` and `sce_sys/param.json` in a DM on
  Discord, not in a public channel or an issue.

I've only played the game on firmware 13.60 so far. On other firmware, pick the Tester role and your firmware in Channels & Roles on [Discord](https://discord.gg/PU9Er858Qp), then post in #007-first-light-testing with your
firmware, game version, what happened and `/data/bond-server/server.log`.

## Building

```sh
make -C server                         # the payload
make -C server test                    # the server's tests, on your computer
scripts/package-console.sh <version>   # a release: the payload and the source zip, in dist/
```

It needs [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) with jansson. For firmware 14.xx it has to be newer than
v0.50; `scripts/check-firmware.py` says which firmwares a payload starts on.

The game content the payload serves (missions, challenges, unlocks, menus) is in `server/content`.
[server/OCTOPUSSY.md](server/OCTOPUSSY.md) says which version of Octopussy the server was last compared with, and what came from it.

The app in `app/bond-server` runs on [PS5 React](https://github.com/half144/ps5-react).
`scripts/get-ps5-react.sh` fetches it and applies `app/ps5-react.patch`, then
`npm run build -- --app-dir ../app/bond-server` from `ps5-react` builds it.

## Support

If it brought your 007 First Light online, you can buy me a coffee.

<a href="https://buymeacoffee.com/theghostonline"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-violet.png" alt="Buy Me a Coffee" height="50"></a> <a href="https://ko-fi.com/theghostonline"><img src="https://raw.githubusercontent.com/theghostonline1/.github/main/assets/kofi-button.png" alt="Support on Ko-fi" height="50"></a>

Can't donate? A star or a bug report with your firmware and game version helps too.
Every release gets posted on Discord, and it's the quickest place to get help: [#007-first-light](https://discord.gg/zsVvzh3SBm).

## Credits

This project includes code and game data from [Octopussy](https://github.com/thepeacockproject/Octopussy) by The
Peacock Project, AGPL-3.0. What game versions 1.4.0 and 1.4.1 added comes from
[xXLinNix's version of it](https://github.com/xXLinNix/Octopussy-v1.3.x), AGPL-3.0, and so do the newer menu, the
mission times and the gadget slots. akoi89 found the fix for games installed on the M.2 drive.

The TacSim progression rules (tiers, scoring, rewards, challenges, the Intel shop
and leaderboards) and the rest of the game content come from an existing PC community
server. This project isn't affiliated with any of them, so please bring problems with it here.

Everything that gets it working on PS5 was built here: the payload (patching
the game, the PSN checks), the backend that runs on the console, and the
reverse engineering of the PS5 version of the game.

## License

AGPL-3.0, see [LICENSE](LICENSE). This repository is the full source code of the payload and the
app, with the game content the payload is built from. Each release also has it as
`007-ps5-src-<version>.zip`.

## Disclaimer

A preservation project for people who own the game. Not affiliated with IOI or
Sony. No game files are included.
