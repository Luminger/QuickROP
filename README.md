<p align="center">
  <img src="icon/transparent.svg" width="160" alt="QuickROP TNT block logo">
</p>

# QuickROP

QuickROP gets [BedROP](https://github.com/falsidge/bedROP) onto a stock Switch 2 without the
Nintendo friends relationship BedROP normally requires. It upgrades Minecraft to 1.18.12 over LDN,
writes the BedROP resource pack into the save through a bug in the QuickJS Behavior Pack debugger,
then upgrades to 1.26.62 where BedROP fires. All you need on the sender side is a homebrew
Switch 1 with the Switch 1 Minecraft cartridge (the Switch 2 cartridge is a different game and
**DOES NOT** work).

## Prerequisites

- A **target Switch 2** with the **Switch 1** Minecraft cartridge (application ID
  `0100D71004694000`; the Switch 2 cartridge is a different title and **DOES NOT** work). The eShop
  version works just as well. No homebrew is needed on the target.
- A **homebrew-capable Switch 1** as the sender, with a microSD card.
- A **microSD card** for the target.

The Switch records the newest Minecraft version it has run and refuses to downgrade,
so the target must not yet have seen a build above 1.18.12. See the [FAQ](#faq) if it has.

## Usage

1. Set up the **target's** microSD card following the
   [kaiHEN](https://github.com/ouncebrew/kaihen) instructions.
2. On the **sender's** microSD card, create a `QuickROP` folder at the root of the card.
3. Place the official, unmodified Minecraft update NSPs (or NSZs) for **1.18.12** and **1.26.62**
   into the `QuickROP` folder. The file names and container layout do not matter; QuickROP
   identifies them by their content and accepts both plain NCAs and NSZ-compressed NCZ entries. If
   both an uncompressed and a compressed copy of one version are present, the uncompressed one is
   tried first and the compressed one is used only if the uncompressed one fails verification.
4. Download the latest
   [bedropFS-kaihen release ZIP](https://github.com/Luminger/bedropFS-kaihen/releases) and place
   the `.zip` file as-is into the `QuickROP` folder. Do **not** unpack it.
5. Copy the latest `quickrop.nro` from the
   [Releases](https://github.com/Luminger/QuickROP/releases) of this repo to the `switch` folder
   on the sender's microSD card.
6. Launch QuickROP from the Album. The app walks you through each stage; the checklist will tell
   you if anything is wrong. See the [FAQ](#faq) for details on specific errors.

## FAQ

**"ldn_mitm must not be present; disable it and reboot".** Delete only
the file `atmosphere/contents/4200000000000010/flags/boot2.flag` from the microSD card, then reboot.
The config app's
runtime toggle leaves `ldn:u` intercepted; the Minecraft join needs the native user LDN service
for its authentication challenge. Keep `exefs.nsp` to restore the sysmodule later.

**An update NSP or NSZ was rejected.** QuickROP checks the update's content, not its container:
the five NCAs, ticket and certificate must match the official Minecraft 1.18.12 or 1.26.62
update byte for byte. Any NSP layout works, and NSZ files with compressed (`.ncz`) content work
too. A different game version (1.18.2 is not 1.18.12), a decrypted or re-encrypted dump, or a
repack whose content differs is rejected; the NSP log line lists the discarded file's entries.
NSZ files compressed with unusually large zstd windows are rejected to stay within the applet's
memory budget. Recompress them at the NSZ tool's default level or provide an NSP.

**QuickROP can't install 1.18.12 on the target.** The Switch remembers the newest Minecraft
version the console has ever run and blocks installing anything older. If the console has already
run a build above 1.18.12, use [VersionForge](https://github.com/MaxLiebe/VersionForge) to reset
the recorded version without a full factory reset. Alternatively, a factory reset erases the record
but wipes the whole console, so back up first.


**Run QuickROP from the Album, never over a game.** It must run as an applet. Launched as a title
override (hold-R over a game) it inherits that game's identity and every LDN share fails, so the
checklist's System check refuses a title override with an error before you reach the share stage.

## How it works

1. **Cartridge.** The target starts with the retail Minecraft cartridge
   (`0100D71004694000`) and no updates installed.
2. **First update.** The sender shares Minecraft 1.18.12 to the target over local wireless
   (Match Version with Local Users).
3. **Exploit.** On 1.18.12, QuickROP drives the QuickJS script debugger to gain code execution
   inside Minecraft, then writes bedROP's resource pack and its activation entry into the save.
4. **Second update.** The sender shares Minecraft 1.26.62 to the target the same way.
5. **bedROP.** On 1.26.62 the written pack activates and runs
   [bedROP](https://github.com/falsidge/bedROP).
6. **kaiHEN.** bedROP loads bedropFS and
   [kaiHEN](https://github.com/ouncebrew/kaihen) on the Switch 2.

QuickROP routes by the target's advertised Minecraft version and skips any stage it has passed.

![QuickROP workflow from Minecraft cartridge through bedROP to kaiHEN](workflow.svg)

## Development

Building from source requires Node.js 24+ and Docker (or a local devkitPro setup).

```sh
make switch-container
```

This produces `build/quickrop.nro`. Use `CONTAINER=podman` for Podman and `JOBS=N` to cap parallel
compilers. With devkitPro installed, set `DEVKITPRO` and run `make switch` instead. `make
switch-host-test` runs the host test suites.

## Credits

- **[falsidge/bedROP](https://github.com/falsidge/bedROP)**: bedROP (V8 exploit and resource pack runner by teseting)
- **[ouncebrew/kaihen](https://github.com/ouncebrew/kaihen)**: kaiHEN
- **[kayvzXD/bedropFS-kaihen](https://github.com/kayvzXD/bedropFS-kaihen)**: combining kaiHEN with bedROP
- **[Gioele Casazza](https://gioele-casazza.itch.io/switch-button-icons-essential-pack)**:
  Switch Button Icons used in QuickROP's UI

## Special thanks

- **[Gezine/CivSwitch](https://github.com/Gezine/CivSwitch)**: original CivSwitch userland exploit
- **[CompSciOrBust/NX-MCP](https://github.com/CompSciOrBust/NX-MCP)**: Switch console tooling
  used during development and testing
- **[pepsipu/ns2jb](https://gitlab.com/pepsipu/ns2jb)**: original ns2jb author. Read his
  [write-up](https://pepsipu.com/blog/2026-10-switch2-jailbreak-ns2jb/)
- **CompSciOrBust**, **cpypwn**, **FifthImpact**, and **Solted** for their help and testing

## License

QuickROP's Switch C++ app, QuickJS debugger script, and tooling use GPL-3.0-or-later. See
[LICENSE](LICENSE). The NRO bundles this license.

Roboto and Roboto Mono are OFL-1.1; both copyright notices and the license are in the
[bundled font notice](romfs/licenses/OFL-1.1.txt).
The controller icons remain CC BY 4.0; see
[their bundled notice](romfs/licenses/Gioele-Casazza-CC-BY-4.0.txt) for the source, license, and
changes.

The NRO links [SDL2, SDL2_ttf, SDL2_image](https://www.libsdl.org/) (zlib license),
[minizip/zlib](https://zlib.net/) (zlib license),
[zstd](https://facebook.github.io/zstd/) (BSD-3-Clause),
[nlohmann/json](https://github.com/nlohmann/json) (MIT), and
[libnx](https://github.com/switchbrew/libnx) (ISC). The QuickJS guest bundle is built with
[esbuild](https://esbuild.github.io/) (MIT) and [TypeScript](https://www.typescriptlang.org/)
(Apache-2.0); neither is shipped in the NRO. Host tests use
[GoogleTest](https://github.com/google/googletest) (BSD-3-Clause).

