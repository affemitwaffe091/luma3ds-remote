# Luma3DS Remote

An experimental, unofficial modification of [Luma3DS](https://github.com/LumaTeam/Luma3DS) v13.5 that adds a network remote-control server to Rosalina, together with a small Python command-line client. Developed as an AI-assisted hobby project with Claude, with testing on a New Nintendo 3DS XL. Not affiliated with or supported by LumaTeam.

## Features

- Capture the top and bottom screens as PNG images.
- Simulate buttons, touchscreen, Circle Pad and C-Stick input, with console-side timing for button holds.
- Browse and transfer SD-card files.
- Inspect running applications and installed titles; manage titles (direct title launching is currently unreliable; see known issues).
- Inspect process memory, and perform other advanced development operations on your own console.
- Query system information and reboot or shut down the console.

The client uses only the Python 3 standard library and does not require DroidDeck. It is intended for Linux, macOS, Windows with Python, and Android via Termux; not all host platforms or console models have been tested.

## Security and safety

**Only enable this experimental remote on a console you own or are authorized to administer, on a trusted isolated local network.** The server uses password authentication over TCP port 4955, but the password and traffic are **not encrypted**. Standard Rosalina InputRedirection uses UDP port 4950 and is not protected by the TCP password. Do not expose either port to the internet, forward these ports on your router, or enable the remote on public/shared Wi-Fi. Use a unique strong password (up to 63 characters, without spaces or line breaks), and stop the remote and InputRedirection when finished. Do not reuse any account password. The client stores its local configuration, including its password, in `~/.config/3ds-rc/config.json`; protect that file and never commit it.

The remote has powerful file, application and memory operations. Incorrect commands can crash the console or cause data loss. Back up your SD card and original `boot.firm` first. This is experimental development software, not a hardened remote administration product.

## Build the firmware

The full modified source is included. The original Luma3DS build requirements are listed in [the upstream README](README.upstream.md#building-from-source): Git, devkitARM/libctru (the devkitPro `3ds-dev` packages), `makerom`, and `firmtool` (v1.1 or later). Ensure the tools are on your PATH.

```sh
git clone https://github.com/affemitwaffe091/luma3ds-remote.git
cd luma3ds-remote
make -j4
```

The output is `boot.firm`. Requires an already boot9strap-enabled console. Back up the existing `boot.firm` on your SD card before replacing it with your build. The initial public source publication does not include a verified prebuilt firmware binary.

## Set up the remote

1. On the console SD card, create `/luma/remote.cfg` with the following format. Replace the placeholder with your own strong password; do not use the example literally.

   ```ini
   password=REPLACE_WITH_YOUR_OWN_PASSWORD
   autostart=0
   ```

2. Boot the modified firmware, connect the console to a trusted local network, open Rosalina (L + Down + Select), and use the miscellaneous menu's **Start remote control** entry. Autostart is optional but disabled in this example.
3. Run the client on a computer or Termux device connected to the same network:

   ```sh
   python3 bridge/3ds config YOUR_3DS_IP YOUR_REMOTE_PASSWORD
   python3 bridge/3ds ping
   python3 bridge/3ds info
   python3 bridge/3ds shot both -o screenshot.png
   python3 bridge/3ds press A
   ```

   Use `python3 bridge/3ds` without arguments for its command reference. On Termux, install Python and Git with `pkg install python git` if needed. No container or pip packages are needed for the client. The password passed as a command argument can be recorded by your shell history; use a private shell session and protect its history.

## Known issues

- **Direct title launching (`3ds launch`) is currently faulty and unreliable.** Do not rely on this command to open applications or games. Instead, navigate the HOME Menu using remote button or touchscreen input (for example, `python3 bridge/3ds press RIGHT` and `python3 bridge/3ds press A`) to select and open the desired title normally.

## Source layout and provenance

- `sysmodules/rosalina/source/remote_control.c`: remote server.
- `sysmodules/rosalina/source/rc_system.inc`: additional system operations.
- `sysmodules/rosalina/include/remote_control.h`: remote server interface.
- `bridge/3ds`: Python command-line client.
- `bridge/mock_server.py`: local development simulator (loopback only; its test password is not for real consoles).

Based on upstream commit [`a50bf165`](https://github.com/LumaTeam/Luma3DS/commit/a50bf165f04f91c1bcf8a9384f773d4855cf50e1). The original remote commits and upstream history are preserved, along with later working-tree changes recovered from the original development environment.

## License and credits

Luma3DS is licensed under GNU GPLv3; see [LICENSE](LICENSE). Existing component-specific licenses and copyright notices are retained. The remote additions are published under GPLv3 as part of this project. Thanks to LumaTeam and all upstream contributors; see [the original README](README.upstream.md#credits). The remote additions were developed with Claude and human-assisted hardware testing.
