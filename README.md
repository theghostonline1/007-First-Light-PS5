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

## How it works

```
007 First Light  ->  bond-server payload (on the PS5)
```

The payload patches the running game in memory so it talks to `127.0.0.1`
instead of IOI, keeps the PSN checks happy offline, and answers every request
itself. The game content it serves is built in. Nothing on disk is changed.

## Requirements

- A jailbroken PS5 that loads payloads (tested with Payload Manager 0.6.1 on 13.60)
- 007 First Light `PPSA11386`, version 01.018.000. The 01.000.000 disc version
  stays offline, the game only goes online from the update on.

## Install

Grab `bond-server-0.3.0.elf` from the [latest release](https://theghostonline.dev/theghostonline/007-First-Light-PS5/releases/latest).

1. **Load the payload.** Load it with Payload Manager, or send it to an elfldr
   on port 9021.
2. **Optional:** add `local/bond-server` to Payload Manager's autoload list so
   it starts on every boot.
3. **Start 007 First Light.** You'll get a notification once the game is
   patched. Press X on the title screen and it connects online.

That's it. No config file is needed.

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

- `http://<ps5-ip>:8007/healthz` shows the payload version and the game's
  online state (40 is connected).
- "Content update required" in game means the console is running the 01.000.000
  disc version, not the update.
- Payload log: `/data/bond-server/server.log` on the PS5.
- Still stuck? [Open an issue](https://theghostonline.dev/theghostonline/007-First-Light-PS5/issues)
  with your firmware and game version.

## Other firmware and game versions

Each 007 First Light build needs its own patch table, so a version other than
01.018.000 won't patch yet. To get yours added, send me two files from your
dump of it: the decrypted `eboot.bin` and `sce_sys/param.json`. Send them to me in a DM on Discord, not in a public channel or an issue.

Only tested on firmware 13.60 so far. On other firmware, pick the Tester role and your firmware in Channels & Roles on [Discord](https://discord.gg/PU9Er858Qp), then post in #007-first-light-testing with your
firmware, game version, what happened and `/data/bond-server/server.log`.

## Building

```sh
make -C server                         # payload: ps5-payload-sdk v0.43+ with jansson
scripts/package-console.sh <version>   # the payload and the source zip, in dist/
```

The game content the payload serves is in `runtime/data` in the source zip.

## Support

If it brought your 007 First Light online, you can buy me a coffee.

<a href="https://buymeacoffee.com/theghostonline"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-violet.png" alt="Buy Me a Coffee" height="50"></a> <a href="https://ko-fi.com/theghostonline"><img src="https://theghostonline.dev/assets/img/kofi-button.png" alt="Support on Ko-fi" height="50"></a>

Can't donate? A star or a bug report with your firmware and game version helps too.
Every release gets posted on Discord, and it's the quickest place to get help: [#007-first-light](https://discord.gg/zsVvzh3SBm).

## Credits

The TacSim progression rules (tiers, scoring, rewards, challenges, the Intel shop
and leaderboards) and the game content come from an existing PC community
server, and the backend includes code ported from
[Octopussy](https://github.com/thepeacockproject/Octopussy) (AGPL-3.0). This
project isn't affiliated with either.

Everything that gets it working on PS5 was built here: the payload (patching
the game, the PSN checks), the backend that runs on the console, and the
reverse engineering of the PS5 version of the game.

## License

AGPL-3.0, see [LICENSE](LICENSE). The full source code of the payload, with the
game content it is built from, is `007-ps5-src-<version>.zip` on every release
page.

## Disclaimer

A preservation project for people who own the game. Not affiliated with IOI or
Sony. No game files are included.
