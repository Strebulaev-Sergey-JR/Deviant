# Privacy

[Main page](README.md)

## What stays on the phone

- Your sign-ins: account names and the sign-in keys of Steam, GOG and Epic, encrypted with keys kept
  in the phone's Keystore. Your password is not saved.
- Downloaded games, saves, settings and logs.

When a game needs the Steam client for Windows, the app signs that client in with the same sign-in,
which it keeps encrypted by Windows in the app's own files.

Signing out removes the saved sign-ins. Uninstalling the app removes everything it keeps, except files
saved to your pictures or downloads.

## Your own games

Games you add are copied into the app's own storage. Your files are only read, never changed or
deleted. A program you add runs with the app's rights: it can reach what the app keeps, sign-ins
included, so add only what you trust.

**Torrents.** Deviant loads only a torrent you give it, and only after you say so. While it loads, the
phone connects to the torrent's trackers, to the DHT network and to other people's computers, and
sends them pieces of what it has. They see your IP address. Once loading ends, all connections close
and nothing more is sent. Without your permission it does not use mobile data. Links and file names
of your torrents are not put into reports or logs by the app.

## What the app connects to

- **Steam:** sign-in, library, downloads, cloud saves, achievements, store, community and chat. Your
  password is encrypted and sent only to Steam.
- **GOG and Epic:** sign-in, library, downloads and their websites, if you connect them.
- **Voice talks and calls:** they are those of Steam's chat, and their sound goes through Steam.
- **GitHub:** checking for and downloading new versions of Deviant and the Windows support.
- **The report service:** only when you send a report.

The stores and the games you play have their own privacy rules. A game may connect to its own servers.

## Microphone

Deviant asks for the microphone only to talk or call in Steam's chat. It is given to Steam's pages and
to no others, and the camera is never given. A talk goes on while you play or use other apps, with a
notification that lets you end it. Deviant does not record or keep what is said.

## Problem reports

Nothing is reported unless you send it. A report has your message, the phone's model, chip, Android
version and free space, the game's name and changed settings, parts of the logs of the game, Steam and
Android, and names of files in the game's folder. Before it is sent, the app removes sign-in keys,
Steam IDs and account names from the text. **What is in the report** shows it in full.

While **Collect detailed data while playing** is on, a file of measurements goes with the report: how
busy the processor, the graphics chip and the memory were, heat and battery, the names of the running
programs and their threads, when each frame and touch came, and the end of the Windows log. Sign-in keys,
Steam IDs and account names are removed from it in the same way. It goes only with **Send**.

If the graphics chip stops answering in a game, the app keeps the last lines of its Android log from that
moment, and the same file goes with the report, with or without the setting.

Pictures and videos you attach are sent as they are: check that they show nothing you would not share.

A report goes through a relay on Cloudflare, which uses your IP address to limit how often reports can
be sent, into a private GitHub repository that only the developers see. **Send another way** hands it
to the app you choose instead.

To ask for a report to be removed, [open an issue](https://github.com/Strebulaev-Sergey-JR/Deviant/issues) with its number only.
