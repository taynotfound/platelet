<div align="center">

<img src="pack/platelet.svg" width="96" alt="">

# Platelet

**A browser that starts a big engine only when a page needs one.**

Text pages are drawn by Platelet's own light engine. WebKit takes the pages that need scripts.
Chromium comes in for protected films and calls. Platelet switches by itself.

For Linux, in Material 3, written in [Blood](https://blood-lang.org/). No account, no telemetry.

[Memory](#memory-comes-first) · [Features](#features) · [Benchmarks](#benchmarks) · [Build it](#build-it) · [Not there yet](#not-there-yet)

<img src="docs/pictures/side-tabs.png" width="900" alt="Platelet with tabs at the side, showing the Wikipedia article about platelets">

</div>

## Three engines, one browser

| Engine | Draws | Runs |
|---|---|---|
| **Light**, Platelet's own | Articles, documentation, simple pages | Inside the browser, with no web engine started |
| **Full**, WebKitGTK | Pages that depend on scripts, sign-in forms or video | From the first page that needs it until the last one closes |
| **Calls**, castLabs' Electron with Widevine | Protected films and music, calls, WebGPU, web push | Only for those. Not in the package: 124 MB, fetched after you agree |

Platelet looks at the page and picks. In doubt it takes the full engine, because a page that works beats a small one.
The button in the address bar shows which engine is at work. Your own choice for a site always wins.

<table>
<tr>
<td width="50%"><img src="docs/pictures/light-engine.png" width="100%" alt="blood-lang.org drawn by the light engine"></td>
<td width="50%"><img src="docs/pictures/full-engine.png" width="100%" alt="A Wikipedia article in the full engine"></td>
</tr>
<tr>
<td align="center">The light engine</td>
<td align="center">The full engine</td>
</tr>
</table>

## Memory comes first

- **Reading starts no web engine.** Neither does the built-in Hacker News reader.
- **Engines quit** when no tab needs them.
- **Background tabs leave memory** after about half a minute. They come back with their history and scroll position.
- **What must stay awake does:** pinned tabs, tabs playing sound, and sites that may send notifications.
- **Web push you do not use costs nothing.** Without a subscription nothing runs for it. With one, a program of 4 MB waits.

How that compares with Firefox and Chromium is for the [benchmarks](#benchmarks) to say. They have not run yet.

## Features

### Reading and watching

- Ad and tracker blocking with EasyList, EasyPrivacy, lists and rules of your own. YouTube's video ads go too
- Dark mode on every site, by Dark Reader
- SponsorBlock, and a calmer YouTube: switches for Shorts, promotions, end cards and autoplay
- **Picture-in-picture** (Alt+P): the video goes on in a small window and keeps its place
- Reader view, saving as PDF, spell checking, two tabs side by side
- Hide a part of a page for good, or give a site its own styles and zoom

<table>
<tr>
<td width="50%"><img src="docs/pictures/hacker-news.png" width="100%" alt="The Hacker News reader with story cards"></td>
<td width="50%"><img src="docs/pictures/picture-in-picture.png" width="100%" alt="A video in a small window above another tab"></td>
</tr>
<tr>
<td align="center">Hacker News, with threads that fold</td>
<td align="center">Picture-in-picture</td>
</tr>
</table>

### An AI beside the page, whichever you like

- **A side panel** (Ctrl+Shift+A) for Claude, ChatGPT, Gemini, Mistral, DuckDuckGo, one on your own computer, or any address
- "Ask about this page" puts the page's text into the AI's input field. **Nothing is sent until you send it.** Private tabs
  are refused and password fields are never read
- **Notes** in the same panel: a general one, and one for each site
- An MCP server lets AI tools list, open and read tabs. Pressing and filling in things is a second switch. Both are off at first

<img src="docs/pictures/side-panel.png" width="900" alt="The side panel with an AI beside an article">

### Signing in

- Bitwarden built in, without its command line program. It fills in logins and offers to save new ones
- **Passkeys** in three places: your Bitwarden vault, a **security key on USB**, or your **phone by QR code**
- Passkeys work inside frames too, as far as the pages around them allow, and in both the full engine and the one for calls
- Each use takes a click

<img src="docs/pictures/passkey.png" width="900" alt="The card that asks before a passkey is used">

### Privacy and safety

- Encrypted DNS, HTTPS only, a proxy of your own, Global Privacy Control, tracking tags cut from links
- Private tabs, and forgetting every site at the next start except those you keep
- Scripts and sound switched for each site
- **VPN and proxy extensions** for all that Platelet sends. If the proxy fails, nothing goes around it
- Page processes in a cage in the AppImage: no files but their cache, no network of their own, no D-Bus, no display
<!-- privacy -->

<details>
<summary>What the cage and the sync leave open</summary>

The cage uses Landlock and seccomp. It needs no rights and no setting, but Linux 6.12 or newer for all of it. It is
only there when the engine is built with `WEBKIT_ROOT`, as for the AppImage.

- Page processes may talk to the sound server.
- The engine for calls can reach the X11 display, where any program can watch the others, and read files in the home
  folder that are not hidden.
- WebKit's processes for the window and the network are not caged at all.
- The key to what your computers share, and the password of a WebDAV server, lie in a file only you can read. Whoever keeps
  the shared files sees their number, size and times, and could put back an older one.

Platelet has had no security audit. Blood calls itself early pre-alpha, and its cryptography and TLS are unaudited. The
WebKitGTK inside an AppImage is only as current as that AppImage.

There is no private channel for reports yet. Please do not put the details of a security hole into a public issue: say that
you have one, and ask for a way to send it.

</details>

### Tabs and windows

- Tabs on top or at either side, in groups, pinned or private, with search among open tabs
- **Any site as an app**: the command `app` puts it into your menu, in a window without bars
- Profiles with their own sign-ins, tabs and settings: `platelet --profile work`
- A small window for links from other programs, which can be kept as a tab
<!-- tabs -->

### Mouse, touchpad, keyboard

- **Mouse gestures** with the right button, off until you switch them on. Each can be changed
- **Swipe** with two fingers to go back and forward, on Wayland
- **Autoscroll** by middle click, off at first
- All commands in one list (Ctrl+Shift+P), and keys of your own
- **A window manager mode** for Hyprland, Sway, i3 and the like: the page, one line, and letters as keys

<table>
<tr>
<td width="50%"><img src="docs/pictures/commands.png" width="100%" alt="The command list over a page"></td>
<td width="50%"><img src="docs/pictures/window-manager.png" width="100%" alt="Window manager mode: a dark page above one line"></td>
</tr>
<tr>
<td align="center">Every command in one list</td>
<td align="center">Window manager mode</td>
</tr>
</table>

<details>
<summary>Keys and commands for window managers</summary>

Start it with `platelet --wm`, or use the switch in the settings.

| Key | | Key | |
|---|---|---|---|
| `o` `t` | open here, in a new tab | `f` `F` `yf` | follow a link, behind, copy it |
| `J` `K` `x` `X` | next, previous, close, bring back | `j` `k` `d` `u` `gg` `G` | scroll |
| `b` `gt` | open tabs, groups | `s` `S` | two tabs side by side, one again |
| `H` `L` `r` | back, forward, reload | `R` `/` | reader, find |
| `:` | all commands | `i` | leave letters to the page, until Escape |

A second start steers the running browser. `platelet --do` lists the commands.

```
# hyprland.conf
bind = SUPER, B, exec, platelet --wm
bind = SUPER SHIFT, J, exec, platelet --do tab-next
bind = SUPER SHIFT, S, exec, platelet --do "open-tab https://blood-lang.org"
```

On Wayland no program may keep itself above the others, so tell your compositor about picture-in-picture:

```
# hyprland.conf
windowrulev2 = float, title:^(Picture-in-Picture)$
windowrulev2 = pin, title:^(Picture-in-Picture)$
# sway config
for_window [title="^Picture-in-Picture$"] floating enable, sticky enable
```

</details>

<details>
<summary>Mouse gestures, and keys of your own</summary>

| Draw | Does | Draw | Does |
|---|---|---|---|
| left | back | up | to the top |
| right | forward | down, up | to the end |
| down | new tab | up, down | reload |
| down, right | close the tab | up, left or right | tab before or after |
| down, left | bring back a closed tab | | |

Keys and gestures go into `~/.config/platelet/keys`, one on each line. A gesture is `mouse:` and its directions:

```
ctrl+shift+y split
gx open-tab https://news.ycombinator.com
mouse:dl reader
mouse:r none
```

</details>

### Yours to shape

Six skins, fourteen themes or a colour of your own, or colours taken from your wallpaper. A look is one line of text you can
keep and share. Ten search engines are there, and you can add more.

<table>
<tr>
<td width="50%"><img src="docs/pictures/look-sunset.png" width="100%" alt="The look page in the sunset theme, dark"></td>
<td width="50%"><img src="docs/pictures/look-solarized.png" width="100%" alt="The look page in the solarized theme, light, square corners, tabs at the side"></td>
</tr>
</table>

### Moving in, moving out, keeping in step

- **Moving in** from Firefox, Zen, Chrome, Chromium, Brave, Vivaldi and others: bookmarks, history, tabs with their groups,
  search engines, extensions, passwords into your Bitwarden vault, and the sign-ins of sites you pick
- **Moving out** as well: bookmarks, history and tabs as files, passwords as CSV
- **Encrypted sync** through a folder (Syncthing or the like) or a WebDAV server such as Nextcloud: bookmarks, open tabs, groups,
  history, extensions and settings, each with a switch. Everything is sealed with your passphrase first (Argon2id, AES-256-GCM)

<img src="docs/pictures/move.png" width="900" alt="The page for moving in, with what was found in another browser">

### The newer parts of the web

- **Web push**: messages from closed sites, over [ntfy](https://ntfy.sh), an ntfy server of your own, Mozilla's service or any
  autopush server. Off until you choose one
- **WebGPU** for the sites that need it, in the engine for calls. Platelet offers it, or use the command `webgpu`
- `blood://` sites: programs written in Blood, run in a sandbox and drawn natively

<details>
<summary>What a push service learns, and what push costs</summary>

The service learns your internet address, when a message comes, how long it is and which server sent it. It cannot read
messages. Mozilla has no published word on other browsers using its service.

Push needs the engine for calls. It starts for each message, with some 200 MB for about half a minute. In between, one
small program waits, with 4 MB. Private tabs get no messages.

</details>

### Extensions

Some extensions made for Firefox or Chrome work, from `platelet://extensions` or the stores themselves. Dark Reader,
Violentmonkey, Stylus and Return YouTube Dislike are among those seen doing their job. Those that stop requests, such as
uBlock Origin, do not work; ad blocking is built in instead.

<details>
<summary>Which extensions were tried, and how they did</summary>

Firefox's 100 most used extensions were checked on 25 December 2026: 52 were started, 48 are refused for what they
ask for. Any other can be tried from `platelet://extensions`.

**Seen doing their main job**

| Extension | Users | |
|---|---|---|
| Dark Reader | 1.4 M | Darkens pages. The same thing is built in. |
| Return YouTube Dislike | 0.8 M | Shows the dislike count on YouTube. |
| Violentmonkey | 0.2 M | Runs user scripts. Opening a `.user.js` link offers to install it. |
| Stylus | 0.1 M | Applies styles to pages. |
| TWP - Translate Web Pages | 0.6 M | Translates whole pages. |
| Cookie-Editor | 0.1 M | Shows, sets and removes cookies. |
| Easy Screenshot | 1.3 M | Takes and saves pictures of the visible page. |
| OneTab | 0.2 M | Lists the open tabs; asks once for a permission. |
| Simple Translate | 0.2 M | Adds its entries to the right-click menu. |

**Mostly seen working**

| Extension | Users | |
|---|---|---|
| SponsorBlock - Skip Sponsorships on YouTube | 0.8 M | Its buttons appear on YouTube; its own skipping was not checked. Skipping is built in and checked. |
| Enhancer for YouTube™ | 0.6 M | Its controls appear under the video; not every option was tried. |
| BetterTTV | 0.5 M | Loads on Twitch; emotes in chat were not checked. |

**Start, main job not tried:** AdBlocker for YouTube™, Grammar and Spell Checker - LanguageTool (reported errors), Reddit Enhancement Suite, Keepa.com - Amazon Price Tracker, Firefox Relay, Video Background Play Fix, Read Aloud: A Text to Speech Voice Reader (reported errors), Ecosia — The search engine that plants trees 🌱, DownThemAll!, Zoom Extension, YouTube NonStop, Unhook: Remove YouTube Recommended Videos Comments, Tab Session Manager, 7TV, YouTube High Definition, Authenticator, Cookie AutoDelete, Awesome Screenshot & Screen Recorder, Google Translator for Firefox (reported errors), Consent-O-Matic, Wappalyzer, Maps Assist & Custom Web Search, SteamDB, Converter Suite & Custom Web Search.

**Install, but cannot do their job.** Platelet says so before installing them.

| Extension | Users | |
|---|---|---|
| Video Download Helper | 1.8 M | Needs to watch requests. |
| ColorZilla | 0.1 M | Its colour picker does nothing. |
| Video Downloader professional | 0.1 M | Its popup fails. |
| Tree Style Tab | 0.1 M | Needs a sidebar. |
| React Developer Tools | 0.2 M | Needs developer tools. |
| Adaptive Tab Bar Color | 0.1 M | Needs to change the look of the browser. |
| NordPass® Password Manager & Digital Vault | 0.1 M | Its script fails. |
| Rakuten: Get Cash Back For Shopping | 0.1 M | Its script fails. |
| Grammarly: AI Writing and Grammar Checker App | 0.5 M | Its background script fails; its account sign-in was not tried. |

**Refused, because they stop or change requests.** WebKit gives extensions no way to do that. Ad and tracker blocking,
Bitwarden and link cleaning are built in instead. uBlock Origin, Adblock Plus, Privacy Badger, AdGuard AdBlocker, AdBlock for Firefox, DuckDuckGo Search & Tracker Protection, AdBlocker Ultimate, Bitwarden Password Manager, Ghostery – Privacy Ad Blocker, Tampermonkey, Facebook Container, To Google Translate, IDM Integration Module, Malwarebytes Browser Guard, ClearURLs, Easy Youtube Video Downloader Express, Search by Image, Capital One Shopping: Save Now, Firefox Multi-Account Containers, LastPass Password Manager, 1Password: Password Manager, Kaspersky Protection 2021, SaveFrom.net helper all-in-1 / youtube downloader, Norton Safe Web, MetaMask – Crypto Wallet, PayPal Honey: Automated Coupons & Rewards, Decentraleyes, NoScript Security Suite, I don't care about cookies, Coupert - Automatic Coupon Finder & Cashback, Proton Pass, Startpage, Browsing Protection by F-Secure, Greasemonkey, KeePassXC-Browser, DeepL: AI translator and writing assistant, Norton Password Manager, РуТрекер - официальный плагин от RuTracker.org, Free Download Manager official extension, EPUBReader, I still don't care about cookies.

**Refused, because they need a program outside the browser:** Cisco Webex Extension, ESET Browser Privacy & Security, iCloud Passwords, Web Threat Shield, Full Page Screenshot - Screen Capture by FireShot, iCloud Bookmarks, GNOME Shell integration.

**From the Chrome Web Store**, fourteen popular ones were started. Dark Reader and Return YouTube Dislike were seen doing
their main job. SponsorBlock, Cookie-Editor, OneTab, Stylus, Tampermonkey, Unhook, Vimium (its link hints did not show in the
one try), Wappalyzer, ColorZilla, GoFullPage and Momentum start without errors. Google Translate starts, its popup reports
errors. uBlock Origin Lite starts but blocks nothing, and Platelet says so first. Extensions with a side panel, and
Chrome's apps and themes, do not work.

</details>

<details>
<summary>VPN and proxy extensions: how they behave, and which were tried</summary>

They steer everything Platelet itself sends: pages in every engine, private tabs, downloads, and what Platelet fetches on
its own. Pages of the light engine load in the full one meanwhile, and Blood sites do not load.

- **They are no VPN for the computer.** Other programs go on as before.
- **If the proxy or the extension does not answer, nothing loads.** That also holds right after Platelet starts. The sign
  in the toolbar turns red, and a click on it offers to go on without the extension.
- **One is in charge at a time**, the first to ask. Your own proxy in the settings comes before all of them.
- **The one in charge sees the name of every site you visit**, in private tabs too, though not the page.
- Until it is ready, only the extension's own pages connect directly, as it has to reach its service to start.

FoxyProxy was seen working in both stores' versions. The others were only started, without an account:

| Extension | Store | What starts | Not tried |
|---|---|---|---|
| FoxyProxy | both | All of it, without errors | SOCKS with a login does not work in it |
| ZeroOmega | both | Popup and options; the Chrome version reports an error | Its own proxies |
| SmartProxy | Firefox | Popup | Its own proxies |
| Proton VPN | both | The page that asks for the VPN permission | Signing in, connecting |
| Windscribe | both | Popup with sign-in | Signing in, connecting |
| NordVPN | both | Popup with sign-in in the Firefox version, privacy question in Chrome's | Signing in, connecting |
| Surfshark | both | Privacy question in the Firefox version, sign-in in Chrome's | Signing in, connecting |
| TunnelBear | Firefox | Popup with sign-in | Signing in, connecting |
| Private Internet Access | Firefox | Popup with sign-in | Signing in, connecting |
| AdGuard VPN | Firefox | Page with its terms and sign-in | Accepting, connecting |
| CyberGhost | Firefox | Popup with its connect button | Connecting |
| VeePN | Firefox | Popup with its privacy question | Accepting, connecting |
| 1VPN | Firefox | Popup with its plans | Connecting |
| Planet VPN | Firefox | Page with its privacy question | Accepting, connecting |
| SetupVPN | Firefox | Popup with its languages | Signing in, connecting |
| Hoxx VPN | Firefox | Opens its conditions; the popup stays empty before | Accepting, connecting |
| Browsec | both | Opens its first page; the popup stays empty before | Accepting, connecting |

Mozilla VPN and ExpressVPN need a program outside the browser and are refused. So are extensions that choose a proxy by
container. Rules that go by tab find nothing to go by.

</details>

## Side by side with others

| | Platelet | Firefox | Brave | Vivaldi |
|---|---|---|---|---|
| Ad and tracker blocking built in | yes | [through add-ons](https://www.firefox.com/en-US/features/adblocker/) | [yes](https://brave.com/shields/) | [yes](https://vivaldi.com/features/ad-blocker/) |
| Tabs at the side | yes | [yes](https://www.firefox.com/en-US/features/vertical-tabs/) | [yes](https://brave.com/features/) | [yes](https://vivaldi.com/features/tab-management/) |
| Picture-in-picture | yes | [yes](https://www.firefox.com/en-US/features/picture-in-picture/) | | |
| Extensions | some | [yes](https://www.firefox.com/en-US/features/) | [Chrome Web Store](https://brave.com/features/) | [Chrome's](https://vivaldi.com/features/) |
| Windows and macOS | no | [yes](https://www.firefox.com/en-US/features/) | [yes](https://brave.com/download/) | [yes](https://vivaldi.com/download/) |
| Releases you can just download | not yet | [yes](https://www.firefox.com/en-US/browsers/desktop/) | [yes](https://brave.com/download/) | [yes](https://vivaldi.com/download/) |

Links are where each entry was checked, in December 2026. An empty cell was not checked.

## Benchmarks

Memory, start time and size beside Firefox and Chromium, measured by a [workflow](.github/workflows/benchmark.yml) anyone
can read. It writes this section, and the raw numbers into [results.json](docs/benchmarks/results.json).

<!-- benchmarks:start -->
> **Placeholders, not measurements.** Nothing has been measured yet. The hatched bars all have the same length and say nothing. Real numbers will come from the benchmark workflow on GitHub.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/memory-5-tabs-idle-dark.svg">
  <img alt="Memory, five tabs, a minute after loading" src="docs/benchmarks/memory-5-tabs-idle-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/memory-1-tab-idle-dark.svg">
  <img alt="Memory, one tab, a minute after loading" src="docs/benchmarks/memory-1-tab-idle-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/first-window-dark.svg">
  <img alt="Time until the first window shows" src="docs/benchmarks/first-window-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/package-size-dark.svg">
  <img alt="Size of the download" src="docs/benchmarks/package-size-light.svg" width="760">
</picture>

<details>
<summary>The other graphs</summary>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/memory-5-tabs-loaded-dark.svg">
  <img alt="Memory, five tabs, just loaded" src="docs/benchmarks/memory-5-tabs-loaded-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/memory-1-tab-loaded-dark.svg">
  <img alt="Memory, one tab, just loaded" src="docs/benchmarks/memory-1-tab-loaded-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/page-title-dark.svg">
  <img alt="Start until the page's title is in the window" src="docs/benchmarks/page-title-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/speedometer-dark.svg">
  <img alt="Speedometer 3" src="docs/benchmarks/speedometer-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/unpacked-size-dark.svg">
  <img alt="Size once unpacked" src="docs/benchmarks/unpacked-size-light.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/live-memory-5-tabs-idle-dark.svg">
  <img alt="Live sites (they change daily): memory, five tabs, after a minute" src="docs/benchmarks/live-memory-5-tabs-idle-light.svg" width="760">
</picture>

</details>

<details>
<summary>Every figure as a table</summary>

> **Placeholders, not measurements.** Nothing has been measured yet. The hatched bars all have the same length and say nothing. Real numbers will come from the benchmark workflow on GitHub.

**Memory (MB)**

| | 1 tab, loaded | 1 tab, 1 min | 5 tabs, loaded | 5 tabs, 1 min |
|---|---:|---:|---:|---:|
| Platelet | – | – | – | – |
| Platelet, tabs never sleep | – | – | – | – |
| Platelet, full engine only | – | – | – | – |
| Platelet, full engine, no sleep | – | – | – | – |
| Firefox | – | – | – | – |
| Chromium | – | – | – | – |

**Time (ms)**

| | First window | Page title |
|---|---:|---:|
| Platelet | – | – |
| Platelet, tabs never sleep | – | – |
| Platelet, full engine only | – | – |
| Platelet, full engine, no sleep | – | – |
| Firefox | – | – |
| Chromium | – | – |

**Size (MB)**

| | Download | Unpacked |
|---|---:|---:|
| Platelet | – | – |
| Firefox | – | – |
| Chromium | – | – |

**Speedometer 3**

| | Score |
|---|---:|
| Platelet | – |
| Firefox | – |
| Chromium | – |

**Live sites (MB)**

A group of its own: these sites change from day to day, and their figures cannot be repeated.

| | 5 tabs, loaded | 5 tabs, 1 min |
|---|---:|---:|
| Platelet | – | – |
| Platelet, tabs never sleep | – | – |
| Firefox | – | – |
| Chromium | – | – |

</details>

<details>
<summary>How it is measured</summary>

`bench/run.py` does it, started by `.github/workflows/benchmark.yml`. Every run has a fresh profile, and
the order of the browsers changes from round to round. The test pages are five local ones written by
`bench/pages.py`, each on a loopback address of its own so that every tab is a site of its own.

- Memory is PSS summed over the whole process tree, so that shared memory is counted once.
- Platelet puts background tabs to sleep after about 30 seconds, and their pages leave memory. That is part of
  the result, so the figures are given with sleep and without. Firefox and Chromium run as they come.
- "Full engine only" makes Platelet use WebKitGTK for the test pages; otherwise it picks for itself, and draws
  simple pages with its own light engine, which shows far less of a page's design than the others do.
- GitHub's runners have no graphics card. Figures from a desktop with one will differ.
- The page's title in the window is not the same as the page being drawn completely.
- The downloads are not alike: Platelet's AppImage carries WebKitGTK with it and leaves out the engine for
  calls (124 MB, fetched when first wanted); Firefox and Chromium use more libraries of the system.
- The Chromium here is Google's "Chrome for Testing" build.

</details>
<!-- benchmarks:end -->

## Build it

There is no release to download yet. You need Linux on x86-64, the [Blood compiler](https://blood-lang.org) 0.0.23, clang 19 or newer,
[wgpu-native](https://github.com/gfx-rs/wgpu-native) v29 and the headers of WebKitGTK 4.1.


```sh
git clone https://github.com/taynotfound/platelet
cd platelet
blood build platelet.main -o platelet
engine/build.sh engine
PLATELET_ENGINE=$PWD/engine ./platelet
```

This quick way uses your system's WebKitGTK and **leaves out the cage around pages**. It has not been tried on a clean machine.

<details>
<summary>All libraries, the cage, the AppImage, tests</summary>

You also need the headers of libsoup 3, OpenSSL, libgcrypt, SQLite, Wayland, xkbcommon, xcb, fontconfig, FreeType, HarfBuzz
and D-Bus. [ci.yml](.github/workflows/ci.yml) names the Ubuntu packages and spells every step out, but has never run.

**With the cage**

    CC=clang WEBKIT_ROOT=/path/to/webkit/usr engine/build.sh OUT_FOLDER

`WEBKIT_ROOT` is an unpacked `libwebkit2gtk-4.1` tree, made relocatable by `engine/relocate.py`. The script changes that
tree, so use a copy and never your system's own. Start Platelet with `PLATELET_ENGINE=OUT_FOLDER`.

**The AppImage**

    pack/appimage.sh BROWSER ENGINE_FOLDER WGPU_LIBRARY APPIMAGETOOL RUNTIME OUT

`ENGINE_FOLDER` is what `engine/build.sh` made, plus the `.js` and `.sh` files of `engine/`, `engine/media/`, and a link
`usr` to the WebKit tree. The result needs a glibc at least as new as the one it was packed on. A program built by hand
remembers the folders it found its libraries in: before handing one to somebody else, build it where those paths say
nothing about you.

**Tests**

    blood check app --all-errors
    blood test app/NAME_tests.blood

`engine/tests` holds the tests of the engines and helpers.

**Where things are:** `app/` is the browser, `engine/` the engines and helpers, `pkg/` Blood's own UI packages with
`pkg/ui/linux` changed, `bench/` the benchmarks, `sites/hello` an example of a `blood://` site.

</details>

## Not there yet

**Limits**

- The light engine shows far less of a page's design than a full web engine.
- Extensions that stop requests, need a program outside the browser, or load their code as modules do not work. Neither does
  the [Claude extension](ROADMAP.md).
- The engine for calls runs no extensions, and has no spell checking, no `window.prompt()` and no location.
- With a proxy, pages of the light engine load in the full one, and Blood sites do not load at all.
- Push messages that are not text arrive damaged, and buttons on notifications are not shown.
- No updates by itself, and no Windows or macOS version.

**Built, but not tried with the real thing**

- Security keys and phones as passkeys: only ones in software
- A film on Netflix: the site opens and a Widevine test film plays, but that needs an account
- Calls with another person on Meet or Teams, and a real camera
- Sync with a real Nextcloud
- Public push services: only a server of our own for tests
- VPN extensions with an account

What comes next is in the [roadmap](ROADMAP.md).

## How it was made

Platelet is written with AI agents (Claude) doing the programming. Its author directs them, and reviews and approves all of
the code before it goes live. Who did what is in the [AI declaration](AI-DECLARATION.md).

## Licence and credit

Platelet is by **Tay März, [taymaerz.de](https://taymaerz.de)**.

**Source available, not open source.** The [licence](LICENSE) is a draft and not in force until its author approves it. As
drafted, you may use, read and change Platelet for free. Changed copies may be passed on, not for money, with credit, under
another name, and with their source. Unchanged copies may not be passed on.

Third party parts keep their own licences: [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES).
