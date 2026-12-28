# <img src="screenshots/title.png" height="56" alt="Deviant">

**Play your Steam, GOG and Epic Games Store games on your Android phone. No PC, no streaming.**

Deviant is a free, open-source Android app that signs in to your Steam, GOG or Epic Games Store
account, downloads the PC games you own and runs their Windows versions right on the phone. GOG and
Epic are new: they have had little testing.

**[Download the APK](https://github.com/Strebulaev-Sergey-JR/Deviant/releases/latest/download/Deviant.apk)** · [Website](https://strebulaev-sergey-jr.github.io/Deviant/) · [User guide](docs/guide.md) · [FAQ](docs/faq.md) ·
[If a game does not work](docs/troubleshooting.md) · [Privacy](PRIVACY.md)

> **Early version.** Many games will not start or will run slowly yet. Tell us what happened on your
> phone in [Issues](https://github.com/Strebulaev-Sergey-JR/Deviant/issues).

## Screenshots

<table>
  <tr>
    <td align="center"><img src="screenshots/library.png" width="260" alt="Deviant library of PC games on an Android phone"><br>Library</td>
    <td align="center"><img src="screenshots/game.png" width="260" alt="Page of a Steam game: play time, Play button, launch settings"><br>Game page</td>
    <td align="center"><img src="screenshots/stores.png" width="260" alt="Choosing Steam, Epic Games Store or GOG"><br>Stores</td>
  </tr>
  <tr>
    <td align="center"><img src="screenshots/presets.png" width="260" alt="Settings presets for a Windows game: performance, quality, battery saver"><br>Presets</td>
    <td align="center"><img src="screenshots/launch-settings.png" width="260" alt="On-screen controls, FPS counter and touch input settings"><br>Launch settings</td>
    <td align="center"><img src="screenshots/languages.png" width="260" alt="Choosing the language of the app"><br>Languages</td>
  </tr>
</table>

<table>
  <tr>
    <td align="center"><img src="screenshots/gamepad.png" width="400" alt="On-screen gamepad over a PC game"><br>On-screen gamepad</td>
    <td align="center"><img src="screenshots/keyboard-mouse.png" width="400" alt="WASD and mouse buttons over a game"><br>Keyboard and mouse layout</td>
  </tr>
  <tr>
    <td align="center"><img src="screenshots/button-editor.png" width="400" alt="Editing the on-screen buttons"><br>Button editor</td>
    <td align="center"><img src="screenshots/landscape.png" width="400" alt="Launch settings in landscape"><br>Held sideways</td>
  </tr>
</table>

## What you get

- One library for all three stores, with each game marked by where it is from
- The Steam store, wishlist, community, friends chat and voice chat, and the GOG and Epic websites
- Downloads that you can pause, resume and queue
- Steam cloud saves and achievements (not yet for GOG and Epic)
- On-screen gamepad or keyboard, physical gamepads and gyro aiming
- Settings for each game: resolution, FPS limit, texture quality and more, with ready-made presets
- Our own Direct3D 8 to 11 and our own x86 translator, both experimental and both used by default
  where the phone can run them, with a switch per game back to DXVK and FEX
- Seven themes, or your own mix of colors
- Twelve languages

## What you need

- A 64-bit ARM phone with Android 11 or newer
- Snapdragon works best. Other chips are experimental.
- A Steam, GOG or Epic Games Store account with games that have a Windows version
- Free space for the games, plus about 500 MB for Windows support

## Start

1. [Download the APK](https://github.com/Strebulaev-Sergey-JR/Deviant/releases/latest/download/Deviant.apk), open it and allow the installation.
2. Choose a store and sign in. For Steam with only one phone, use **Sign in with a password**.
3. Open a game, tap **Download**, then **Play**.

The first start downloads Windows support and takes a few minutes. The [user guide](docs/guide.md)
tells the rest.

## Questions

**Can I play Steam games on Android without a PC?** Yes. Deviant downloads a game to the phone and
runs it there. No computer has to be switched on.

**Is this Steam Link or cloud gaming?** No. Those show on your phone a game that runs on another
machine. With Deviant the game runs on the phone itself.

**Which Windows games work?** Not all of them: many will not start or will run slowly yet. Games with
anti-cheat may not start.

**Is it free?** Yes. Deviant is free software, and you play the games you own.

**What runs the Windows games?** Wine runs the Windows program, FEX translates its x86 code for the
phone's ARM processor, and DXVK turns Direct3D into Vulkan.

More in the [FAQ](docs/faq.md).

## Before you sign in

- Deviant is unofficial. No store has approved it, and using it may carry a risk for your Steam, GOG
  or Epic account.
- Games with anti-cheat may not start, and playing them online could get your account banned from them.
  Deviant warns you before each start.
- Saved sign-ins are encrypted with keys kept in the phone's Keystore. See [Privacy](PRIVACY.md).

## What GOG and Epic games do not have yet

Cloud saves and achievements. Some games cannot be downloaded or started: old GOG games that only have
the earlier kind of download, Epic games whose files are encrypted, and Epic games that need another
company's launcher. Additions bought for an Epic game are not downloaded.

## License

Deviant is free software under the [GNU GPL 3.0](LICENSE). Third-party components are listed in
[NOTICES](NOTICES). Steam, GOG and Epic Games Store are trademarks of their owners; Deviant is not affiliated with Valve,
GOG or Epic Games.

## Star history

<a href="https://star-history.com/#Strebulaev-Sergey-JR/Deviant&Date">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=Strebulaev-Sergey-JR/Deviant&type=Date&theme=dark">
    <img alt="Chart of Deviant stars on GitHub over time" src="https://api.star-history.com/svg?repos=Strebulaev-Sergey-JR/Deviant&type=Date">
  </picture>
</a>
