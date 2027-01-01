# Watch Together

**Watch YouTube, web videos and your own films with friends, in sync, on a jailbroken PS5.**

One PS5 opens a room. Friends join from their own PS5, or from any phone or PC in the browser with
nothing to install. Press pause, and it pauses for everyone.

![Home screen](docs/screenshots/home.png)

| The lobby | Your profile |
| --- | --- |
| ![Lobby, with the codes covered](docs/screenshots/lobby.png) | ![Profile](docs/screenshots/profile.png) |

## Features

### Watch in sync
- Play, pause, jump and skip together. Everyone in the room can use the controls.
- **Up to 12 people** in a room: PS5s, phones and PCs mixed.
- **No account and no outside server.** The room runs on the host's PS5.
- A shared queue for up to 50 videos.

### Three ways to find something to watch
- **YouTube:** search from the couch or from your phone, in up to 1080p.
- **Link:** paste a direct link to a video file.
- **Network folder:** play your own films from a PC, Mac or NAS (SMB 2 or 3), including MP4, MKV, WebM, AVI
  and TS.

### Easy to join
- Scan the QR code with a phone, open the link on a PC, or type the room code on another PS5.
- **Optimized for iPhone Duo:** the page adapts to the outer and inner screens, upright or sideways. Open it
  sideways to get the video and the chat next to each other.
- **Friends outside your home** can join too. The app can open the port on your router (UPnP) and
  closes it again when the room ends.

### Chat while you watch
- Messages pop up over the video with the sender's name and picture.
- Quick replies, or type your own next to the video without covering it.
- Three sizes for chat messages: small, medium and large.
- See who joins and who leaves.

### Make it yours
- **42 pictures:** 18 avatars and 24 icons, with a Favorites tab.
- Or use your first letter or a photo of your own: pick one on your phone, or put `avatar.jpg` or `avatar.png`
  in `/data/watch-together` on the PS5.

### Made for the PS5
- Neon home, lobby and profile screens, made for the controller.
- Opening film (any button skips it) and its own home screen background.
- Picture quality of 480p, 720p or 1080p.
- A "Watch party is over!" screen for everyone when the host closes the room.

## Install

You need a jailbroken PS5 with [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) running. To **host** a
room you also need an ELF loader on port 9021. Joining works without one.

1. Download `WatchTogether-<version>.zip` from [Releases](../../releases/latest) and unpack it.
2. Copy the `PPSA99701` folder to `/data/homebrew/` on the PS5, for example over FTP.
3. Wait for Watch Together to appear on the home screen, and open it.

**Updating:** close the app, then copy the new folder over the old one. Your name and settings are kept.

## Start a watch party

1. Choose **Start a Room**.
2. Friends on your Wi-Fi scan the QR code, open the link, or type the 12-character code on their PS5.
3. For friends elsewhere, choose **Invite Friends** and share the code it shows.
4. Choose **Find a Video** and pick something.

| Button | While watching |
| --- | --- |
| Cross | Play or pause |
| Left / right | Back or forward 10 seconds |
| Up / down | Volume on this PS5 |
| Triangle | Find a video (L1 / R1: YouTube, Link, Network folder) |
| Square | Chat |
| R1 | Next in the queue |
| OPTIONS | Codes, people, queue, picture quality, leave |

## Compatibility

Tested on one PS5 on firmware **13.60**. Other firmwares are untested; reports are welcome.

YouTube playback, rooms and phones joining work on that console. Links, network folders and smooth playback on
iPhones have been tested on a PC but not yet confirmed with a real PS5. The iPhone Duo layout was checked at
its screen sizes, not on the phone itself.

## Privacy and safety

- **Share a code only with people you want in the room.** The connection is plain HTTP, protected by the
  room code.
- A code shown by **Invite Friends** contains your internet address, and the home code your PS5's address
  at home. Cover them, and the QR code, in screenshots and streams.
- Network folder passwords are forgotten when the app closes. If you choose "Remember", the password is saved in
  `/data/watch-together/folders.json`, **not encrypted**.
- Photos picked on a phone stay on the host's PS5, only while the room is open, and are shown to people in
  the room.

## Good to know

- Live streams, and videos YouTube only gives to signed-in or older viewers, do not play.
- Some videos may not be shown on other websites, so friends in a browser cannot see those.
- Links must lead to a video file, not a web page or a stream list (.m3u8).
- No subtitles or HDR. Browsers play fewer film types than a PS5: MP4 with H.264 and AAC works everywhere.
- Films from a link or a folder go through the host's PS5, so friends outside need the host's upload speed to
  be higher than the film's data rate.
- PS5 screens show Latin, Greek and Cyrillic text, not emoji or Asian scripts.
- YouTube changes now and then and can break playback until an update. Its settings are in
  `assets/youtube.json`; a copy in `/data/watch-together/` replaces them.

**Friends outside cannot join?** Turn on UPnP in the router, or forward TCP port 41780 to the PS5 and give
friends `http://<your internet address>:41780/#<last 4 characters of the code>`. Some internet providers
share one address between homes; then a friend has to host.

**Something wrong?** Open an issue with your firmware and what happened. `/data/watch-together/log.txt` can
help, but it can contain addresses and video names, so read it before posting.

## Build from source

On Linux or WSL (Ubuntu 24.04):

```sh
sudo apt install clang-18 lld-18 llvm-18 ninja-build pkg-config python3 wget unzip make
bash build.sh
```

The app is then in `dist/PPSA99701`. `bash tests/run-app.sh` runs the PC tests; `tests/build-host.sh` says
what they need.

`src/room.cpp` holds the rules, `room_server.cpp` and `room_client.cpp` the network, `player.cpp` the
video, `media.cpp` and `smb.cpp` the files, `app.cpp` what buttons do, `app_draw.cpp` the screens, and
`platform_ps5.cpp` everything that talks to the console. A PS5 app may not accept connections itself, so
the app sends `helper/gateway.c` to the ELF loader, which passes friends on and ends when the room closes.

## License and credits

GPL-3.0-or-later. Built on [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) and
[pacbrew-repo](https://github.com/ps5-payload-dev/pacbrew-repo),
[ps5-native-app-boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate),
[FFmpeg](https://ffmpeg.org/), [curl](https://curl.se/) and [libsmb2](https://github.com/sahlberg/libsmb2). Everything else
is in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Independent homebrew, not affiliated with Sony Interactive Entertainment, YouTube or Google.
