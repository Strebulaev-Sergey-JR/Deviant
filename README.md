# <img src="screenshots/title.png" height="56" alt="Deviant">

**Play your Steam games on your Android phone. No PC, no streaming.**

Deviant is a free, open-source Android app that signs in to your Steam account, downloads the PC games
you own and runs their Windows versions right on the phone.

**[Download the APK](https://github.com/Strebulaev-Sergey-JR/Deviant/releases/latest/download/Deviant.apk)** · [User guide](docs/guide.md) · [FAQ](docs/faq.md) ·
[If a game does not work](docs/troubleshooting.md) · [Privacy](PRIVACY.md)

> **Early version.** Many games will not start or will run slowly yet. Tell us what happened on your
> phone in [Issues](https://github.com/Strebulaev-Sergey-JR/Deviant/issues).

![Deviant: a Steam game library on an Android phone](screenshots/library.png)

| Game page | Launch settings |
|---|---|
| ![Page of a Steam game in Deviant](screenshots/game.png) | ![Launch settings of a Windows game: preset, resolution, FPS limit, controls](screenshots/launch-settings.png) |

## What you get

- Your Steam library, the store, wishlist, community, friends chat and voice chat in one app
- Downloads that you can pause, resume and queue
- Steam cloud saves and achievements
- On-screen gamepad or keyboard, physical gamepads and gyro aiming
- Settings for each game: resolution, FPS limit, texture quality and more, with ready-made presets
- Our own Direct3D 8 to 11 and our own x86 translator, both experimental, as a switch per game
  next to DXVK and FEX
- Seven themes, or your own mix of colors
- Twelve languages

## What you need

- A 64-bit ARM phone with Android 11 or newer
- Snapdragon works best. Other chips are experimental.
- A Steam account with games that have a Windows version
- Free space for the games, plus about 500 MB for Windows support

## Start

1. [Download the APK](https://github.com/Strebulaev-Sergey-JR/Deviant/releases/latest/download/Deviant.apk), open it and allow the installation.
2. Sign in to Steam. With only one phone, use **Sign in with a password**.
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

**Is it free?** Yes. Deviant is free software, and you play the games you own on Steam.

**What runs the Windows games?** Wine runs the Windows program, FEX translates its x86 code for the
phone's ARM processor, and DXVK turns Direct3D into Vulkan.

More in the [FAQ](docs/faq.md).

## Before you sign in

- Deviant is unofficial. Valve has not approved it, and using it may carry a risk for your Steam
  account.
- Games with anti-cheat may not start, and playing them online could get your account banned from them.
  Deviant warns you before each start.
- The saved sign-in is encrypted with a key kept in the phone's Keystore. See [Privacy](PRIVACY.md).

## License

Deviant is free software under the [GNU GPL 3.0](LICENSE). Third-party components are listed in
[NOTICES](NOTICES). Steam is a trademark of Valve Corporation; Deviant is not affiliated with Valve.

## Star history

<a href="https://star-history.com/#Strebulaev-Sergey-JR/Deviant&Date">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=Strebulaev-Sergey-JR/Deviant&type=Date&theme=dark">
    <img alt="Chart of Deviant stars on GitHub over time" src="https://api.star-history.com/svg?repos=Strebulaev-Sergey-JR/Deviant&type=Date">
  </picture>
</a>
