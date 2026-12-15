# SuperTux Multiplayer

A modified SuperTux with network play: play the campaign or any level
together, each player on their own computer.

This is a mod of [SuperTux](https://github.com/SuperTux/supertux). It is not
the official game. All game art, levels and music come from SuperTux and stay
under their own licenses (see `LICENSE.txt` and the `data` folder).

![The lobby, with the level picture, chat and ready button](docs/netplay/lobby.png)

![Three players in the same level](docs/netplay/game.png)

## Download

Get the newest test build from the
[releases page](https://github.com/moade771/ST-MP/releases/latest).

1. Download `SuperTux-Multiplayer-<date>.zip` and unzip the whole folder.
2. Double-click `Play SuperTux.bat`.
3. Everyone who plays with you needs this same build.

The build is for Windows 10 and 11, 64-bit. Windows may warn that it is
unsigned.

## How to play

### On the same network

1. The host opens **Network Multiplayer** > **Host a game** and picks a level
   or a whole campaign.
2. The others open **Network Multiplayer** and click the game in the list.
3. Everyone presses **I'm ready!**, then the host presses **Start game**.

### Over the internet

You do not open ports and you do not change your router.

1. The host turns on **Internet play** in the lobby.
2. A room code appears. The host presses **Copy** and sends the code to
   friends.
3. The others paste the code on the first multiplayer screen and press
   **Join**.

The game runs directly between the computers. To find each other, both sides
ask public STUN servers for their own address and swap it, encrypted, through
the public message service `ntfy.sh`. Players can see each other's public IP
address, so give the code only to people you trust.

If two routers are both strict (mobile internet, school or office networks), a
direct connection is not possible. In that case ask someone else to host, or
use a virtual network app.

Windows Firewall: allow SuperTux when it asks. The game uses UDP port 3474, and
UDP port 3475 to find games on the local network.

## What this mod adds

- A lobby of its own: a snowy night scene where each player is a Tux. Players
  drop in when they join, hop when they are ready, and show what they say in
  speech bubbles.
- LAN play: the host is found automatically, no address to type.
- Internet play with room codes: no port forwarding, no router settings.
- Chat in the lobby and in the game. Press Esc in a game for chat, pause and
  leave.
- Level picker with worlds, search and a picture of the level you point at.
- New players can join a level that is already running.
- The campaign worldmap runs on every machine and stays in step. The host
  sends its solved and perfect levels, so a campaign keeps its progress
  between games.
- Input delay is set from the measured ping, so slow connections do not stall
  the game.

## Build from source

The mod uses the same build as SuperTux. See `INSTALL.md` for the tools you
need, then:

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target supertux2
```

To check the netplay code without playing, run:

```sh
supertux2 --netplay-selftest --datadir data
```

## Known limits

- Every player must run the same build. The network protocol changed, so an
  old build cannot join.
- A direct connection can fail between two strict routers.
- Progress is kept per computer, in that computer's SuperTux save profile.

## Problems

The game writes a log to `%APPDATA%\SuperTux\supertux2\console.err` on
Windows. Send that file when you report a problem.

## License

The code is under the GNU General Public License version 3 or later. See
`LICENSE.txt`. The data files keep their own licenses.
