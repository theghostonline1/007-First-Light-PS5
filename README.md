# 007 First Light PS5 Online

[![Buy Me a Coffee](https://img.shields.io/badge/Buy_Me_a_Coffee-Support_this_project-8466FF?style=for-the-badge&logo=buymeacoffee&logoColor=white)](https://buymeacoffee.com/theghostonline) [![Discord](https://img.shields.io/badge/Discord-%23007--first--light-8466FF?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/zsVvzh3SBm)

007 First Light (`PPSA11386`) online on a jailbroken PS5, with no IOI servers
involved. A small payload on the console points the game at a backend server
on your own network, so the online features and TacSim work.

## What works

Tested on a PS5 on firmware 13.60 with game version 01.018.000:

- Connects online
- TacSim menus load: escalations with their tiers, operations and activities
- Challenges, Intel shop and inventory
- Leaderboards

The backend also handles finishing TacSim missions: tier unlocks, scores, XP
and Intel rewards, and your best score ranked into the leaderboard.

## How it works

```
007 First Light  ->  bond-server payload (on the PS5)  ->  backend server (on your PC/Mac)
```

The payload patches the running game in memory so it talks to `127.0.0.1`
instead of IOI, keeps the PSN checks happy offline, and forwards every request
to the backend. Nothing on disk is changed.

## Requirements

- A jailbroken PS5 that loads payloads (tested with Payload Manager 0.6.1 on 13.60)
- 007 First Light `PPSA11386`, version 01.018.000. The 01.000.000 disc version
  stays offline, the game only goes online from the update on.
- A computer on the same network to run the backend

## Install

Grab two things from the [latest release](https://theghostonline.dev/theghostonline/007-First-Light-PS5/releases/latest):
`bond-server-0.2.0.elf` for the PS5, and the backend zip for your computer
(Windows, macOS Apple Silicon, macOS Intel or Linux). There's nothing else to
install.

1. **Start the backend.** Unzip it, then:
   - Windows: double-click `Start Server.cmd` (allow it through the firewall when Windows asks)
   - macOS: right-click `start.command` and pick Open the first time
   - Linux: open a terminal in the folder and run `sh start.sh`

   It shows a line like `upstream = http://192.168.1.100:8417`.
2. **Point the payload at it.** Put that line in the `config.ini` from the zip
   and copy it to the PS5 as `/data/bond-server/config.ini`.
3. **Load the payload.** Load `bond-server-0.2.0.elf` with Payload Manager,
   or send it to an elfldr on port 9021.
4. **Optional:** add `local/bond-server` to Payload Manager's autoload list so
   it starts on every boot.
5. **Start 007 First Light.** You'll get a notification once the game is
   patched, then it connects online by itself.

## Using it

Keep the backend window open whenever you play. Your progress is saved in the
backend folder (`userdata/`), so keep that folder when you update.

## Troubleshooting

- Not connecting? Check the backend window is still open and that the IP in
  `config.ini` matches the one it shows.
- `http://<ps5-ip>:8007/healthz` shows the payload version, whether it can
  reach the backend, and the game's online state (40 is connected).
- "Content update required" in game means the console is running the 01.000.000
  disc version, not the update.
- Payload log: `/data/bond-server/server.log` on the PS5.
- Still stuck? [Open an issue](https://theghostonline.dev/theghostonline/007-First-Light-PS5/issues)
  with your firmware and game version.

## Building

```sh
make -C server                        # payload: ps5-payload-sdk v0.43+ with jansson
scripts/backend.sh build              # backend and its content data
scripts/package-release.sh <version>  # release zips
```

## Support

If it brought your 007 First Light online, you can buy me a coffee.

<a href="https://buymeacoffee.com/theghostonline"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-violet.png" alt="Buy Me a Coffee" height="50"></a>

Can't donate? A star or a bug report with your firmware and game version helps too.
Every release gets posted on Discord, and it's the quickest place to get help: [#007-first-light](https://discord.gg/zsVvzh3SBm).

## Credits

The TacSim progression rules (tiers, scoring, rewards, challenges, the Intel shop
and leaderboards) and the game content the backend serves come from an existing
PC community server, and the backend's server code (logins, config, database)
includes code from [Octopussy](https://github.com/thepeacockproject/Octopussy)
(AGPL-3.0). This project isn't affiliated with either.

Everything that gets it working on PS5 was built here: the payload (patching
the game, the PSN checks, forwarding to the backend), the PS5 changes to the
backend, the release launcher, and the reverse engineering of the PS5 version
of the game. Every change made to the backend is listed in `PS5-CHANGES.md` in
the backend zip.

## License

AGPL-3.0, see [LICENSE](LICENSE). The full source code of the backend, with
every change made to Octopussy, comes with it: it's `source-code.zip` inside every
backend zip, and `007-ps5-backend-src-<version>.zip` on every release page.

## Disclaimer

A preservation project for people who own the game. Not affiliated with IOI or
Sony. No game files are included.
