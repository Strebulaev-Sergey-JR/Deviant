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

**Torrents.** Deviant loads only a torrent you give it, and only after you say so. While it asks what
a magnet link holds and while it loads, the phone connects to the torrent's trackers and web servers,
to the DHT network (first through `dht.libtorrent.org`) and to other people's computers. While it
loads, it sends them pieces of what it has. They see your IP address. When loading ends or is paused,
all connections close and nothing more is sent. Without your permission it does not use mobile data.
The app puts no torrent links or peer addresses into reports or logs. A report you send about a game
you added has its name and the names of files in its folder, as for any game.

## What the app connects to

- **Steam:** sign-in, library, downloads, cloud saves, achievements, store, community and chat. Your
  password is encrypted and sent only to Steam.
- **GOG and Epic:** sign-in, library, downloads and their websites, if you connect them.
- **Voice talks and calls:** they are those of Steam's chat, and their sound goes through Steam.
- **GitHub:** checking for and downloading new versions of Deviant and the Windows support.
- **The report service:** only when you send a report.

The stores and the games you play have their own privacy rules. A game may connect to its own servers.

## Microphone

Deviant asks for the microphone to talk or call in Steam's chat, to dictate a message in the chat over a
game, and for games that listen to the player. Of web pages only Steam's are given it, and the camera is
never given. What you dictate is turned into text by the phone's speech recognition app, by its own rules. A talk goes on while you play or use other apps, with a
notification that lets you end it. Deviant does not record or keep what is said.

## Problem reports

Nothing is reported unless you send it. A report has your message, the phone's model, chip, Android
version and free space, the game's name and changed settings, parts of the logs of the game, Steam and
Android, and names of files in the game's folder. After a dictation that failed it also has the error
numbers, the names of the speech recognition apps tried, the language and how it ended, never what was said. Before it is sent, the app removes sign-in keys,
Steam IDs and account names from the text. **What is in the report** shows it in full.

Pictures and videos you attach are sent as they are: check that they show nothing you would not share.

A report goes through a relay on Cloudflare, which uses your IP address to limit how often reports can
be sent, into a private GitHub repository that only the developers see. **Send another way** hands it
to the app you choose instead.

## Collect Steam pages

A button in the settings, for fixing how Steam's pages look in the app. It opens the pages of the
Steam menu, your profile, the chat and a friend's menu in it one by one, and presses nothing that buys,
trades or sends. As when you open them yourself, Steam counts the notifications and new items as seen,
and opening the chat may show you as online to your friends and mark messages as read.

Of each part of a page only this is kept: its kind, the names Steam's public style sheets or the app's
own look give it (other names are replaced by a question mark, numbers in them are masked), its role,
place and size, a few style values such as colors and spacing, and how long its text is. The size of the
window is sent too. No text, names, amounts, addresses,
links, pictures or typed values are kept. The report also has the app and Android versions and the
phone's model.

Nothing is sent until you have seen it all and pressed **Send**. It goes the same way as a problem
report, as one compressed file.

To ask for a report to be removed, [open an issue](https://github.com/Strebulaev-Sergey-JR/Deviant/issues) with its number only.
