# A Windows game does not work on Android: what to try

[User guide](guide.md)

Deviant is an early version, and some games will not work whatever is changed. Change one thing at a
time in the game's **Launch settings**, under **Advanced**.

| What happens | What to try |
|---|---|
| The game does not start or crashes | **x86 translator**: switch it. **Settings preset**: **Compatibility** |
| Black or broken picture | **Direct3D renderer**: switch it |
| The game freezes | Turn off **Fast thread synchronisation** |
| It crashes only with fast translation | Turn off **Fast x86 translation** |
| The game says it needs AVX | Turn on **AVX instructions** |
| The game closes during play, often on phones with little memory | Lower **Texture quality**, turn on **Compress textures** or **Save RAM** |
| Low FPS or heat | Lower **Resolution**, set an **FPS limit** |
| A launcher opens, or nothing | Choose another **Executable** |
| Files may be damaged or old | **Check for a game update**, then **Check files** |
| The download fails | Check free space and the connection, then try again |
| Steam no longer accepts the sign-in | Sign out in **Settings** and sign in again |
| GOG or Epic no longer accepts the sign-in | Connect the store again in **Settings** |
| "Your account is playing on another device" | Close the game on the other device |

**Reset launch settings** brings a game back to how it was.

## What may not work

- Games with anti-cheat may not start, and playing them online can get an account banned.
- Games that need Direct3D 12 often do not start.
- Games that have no Windows version, and VR games, do not run here.
- Chips other than Snapdragon are experimental.
- Old GOG games with only the earlier kind of download, encrypted Epic games and Epic games that need
  another company's launcher cannot be downloaded or started.

## Send a report

Use **Report a problem** in Settings, or **Send report** where a game failed. Write what happened and
send; no account is needed. **What is in the report** shows everything that goes with your message.
See [Privacy](../PRIVACY.md).

If a game is slow, turn on **Collect detailed data while playing** in the report window, start the game,
play the slow place for a few minutes and send a report. Turn it off afterwards: it may cause stutters.

If you have a GitHub account, you can also [open an issue](https://github.com/Strebulaev-Sergey-JR/Deviant/issues/new/choose). Issues are public.
