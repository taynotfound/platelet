<div align="center">

<img src="pack/platelet.svg" width="96" alt="">

# Platelet

### The browser that keeps the heavy web engine for the sites that need it

A lightweight browser for Linux, written in [Blood](https://blood-lang.org/). It draws articles, documentation and Hacker News
itself, brings in WebKit for real web apps, and Chromium for calls and protected video.

**No account. No telemetry. Ad blocking, Bitwarden, SponsorBlock and dark mode built in.**

[**Download the testing alpha**](https://github.com/taynotfound/platelet/releases) · [Features](#features) · [Benchmarks](#benchmarks) · [Known problems](#known-problems) · [Report a problem](https://github.com/taynotfound/platelet/issues/new/choose)

</div>

> [!WARNING]
> **This is a public testing alpha.** Expect bugs, crashes and missing pieces, and keep your usual browser installed.
> Platelet has had no security audit and its code has not been fully reviewed by a person yet, so please do not use it for
> banking or anything you cannot afford to lose. **Found something broken? [Tell us](https://github.com/taynotfound/platelet/issues/new/choose).** That is what this alpha is for.

<div align="center">

<img src="docs/pictures/side-tabs.png" width="900" alt="Platelet with tabs at the side, showing the Wikipedia article about platelets">

</div>

## Why Platelet

- **Light where it can be.** Ordinary pages get a small engine of their own, and heavier ones stop once no tab needs them.
  Five test pages took 331 MB a minute after loading, against 554 MB in Chromium, 667 MB in Firefox and 878 MB in Zen.
  [How that was measured, and where Platelet is not ahead](#benchmarks).
- **The usual extensions are already in.** Ad and tracker blocking, Bitwarden with passkeys, SponsorBlock, dark mode for every site.
- **Yours to shape.** Skins, tabs on top or at the side, containers, workspaces, a window manager mode, and a style editor that
  changes how any site looks.
- **Yours to keep.** Encrypted sync goes through your own folder or WebDAV server. There is no Platelet account.

## Download

**Linux:** you need x86-64 with glibc 2.39 or newer, such as Ubuntu 24.04, Fedora 40 or a current Arch.

1. Get `Platelet-x86_64.AppImage` from the [releases](https://github.com/taynotfound/platelet/releases).
2. Make it executable and start it:

```sh
chmod +x Platelet-x86_64.AppImage
./Platelet-x86_64.AppImage
```

If it says that it cannot mount the AppImage, install `fuse3`, or start it with `--appimage-extract-and-run`.
From 0.1.0-alpha.2 on, Platelet asks GitHub once a day whether there is a newer version, and tells you. It fetches nothing
before you say so, checks the file's SHA-256, and uses the new version from the next start on. You can turn this off or look
yourself on `platelet://about`. If you have 0.1.0-alpha.1, download the new version by hand once.

**Windows:** a first test version for 64-bit Windows 10 and 11. Get `Platelet-windows-x64.zip` from the same place, unpack all of
it and open `platelet.exe`. It is not signed, so Windows will probably warn about an unknown publisher: "More info", then "Run
anyway". It shows pages with Chromium, does not update itself, and lacks extensions, Bitwarden, sync and more. The notes of the
release list what is missing.

### What to test

Things we could not try ourselves, so your report helps most here:

- Netflix, Disney+ and other protected video
- Calls on Meet, Teams and the like, with other people
- USB security keys, and passkeys on your phone
- Touch screens: tapping, a long press for the menu, scrolling, and pinching
- Your own Bitwarden login, and sync with a Nextcloud server
- Any site that looks wrong or does not load

## Engines

| Engine | Used for | When it runs |
|---|---|---|
| Light ([Hemoglobin](https://github.com/G-man3207/Hemoglobin)) | ordinary pages, with their scripts and logins | while a tab needs it |
| Full (WebKitGTK) | web apps such as Google Docs or Discord, YouTube, private tabs, containers | while a tab needs it |
| Calls (castLabs Electron with Widevine) | protected video and music, calls, WebGPU, web push | while a tab needs it. It is a separate 124 MB download and Platelet asks first |

Platelet picks the engine for each page. The button in the address bar shows which one is active, and a click on it changes
to the other: do that when a page looks wrong. Platelet remembers your choice for the site. Cookies and what a page has
stored come along, so you stay signed in. A site that opens in another engine than last time brings its sign-in from
there as well, even when that engine no longer runs.

Hemoglobin is a separate program by Gustaf Ekfeldt, written in Blood from scratch. Platelet carries [a modified
version](https://github.com/taynotfound/Hemoglobin) of it. It is young. Each page runs in a process of its own, which
the kernel keeps from files, the network and other programs. Private tabs, containers, your own DNS server and a proxy
always use WebKit, and so do printing, link letters, split view and reading a page in the AI side panel. Where
Hemoglobin is missing, Platelet draws text pages itself and leaves the rest to WebKit.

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

## Memory

Ordinary pages stay out of WebKit, which needs more memory for them: 476 MB against 186 MB for one test page. Each engine is stopped again once no tab uses it.

Background tabs are unloaded after about half a minute and keep their history and scroll position. A moon on their icon shows it. Pinned
tabs, tabs that play sound, pages with a film stopped midway in the last ten minutes or with something typed in, and sites that may send
you notifications stay loaded. So do the sites you choose, in the settings or in a tab's menu, and all of them with "Let tabs sleep" off.

Pages in the full engine are drawn without the graphics card at first, because its driver takes up to 90 MB for each of them.
A page that is too slow that way is loaded again with the card, and its site has it from then on until you close Platelet. If
you have already typed something or been there for a while, Platelet only tells you, so that nothing is lost.

In full screen on Wayland, a page the graphics card draws goes to the desktop without a copy through memory. That takes about half
the processor time for a film on YouTube. If pictures look wrong there, start Platelet with `PLATELET_COPY=1`, and please report it.

Numbers compared to Firefox, Zen and Chromium are under [Benchmarks](#benchmarks).

## Features

### Reading and video

- Ad and tracker blocking with EasyList and EasyPrivacy, plus your own lists and rules. Also blocks YouTube's video ads
- Dark mode for every site (uses Dark Reader)
- SponsorBlock, and switches for YouTube: hide Shorts, promotions and end cards, autoplay, and videos as sharp as the player is large
- Films and songs go on where you stopped them: when their tab was unloaded, after a reload or a crash, and, if they last ten
  minutes or more, whenever you open them again. The places are kept with the history and go with it
- A reading list: Ctrl+Shift+Y keeps a page for later, Ctrl+Shift+L shows the list. Links have it in their menu
- Media keys, and the player in the panel and on the lock screen (MPRIS), for films and songs in the full engine. Private tabs do
  not give their title there
- Picture-in-picture (Alt+P)
- Reader view, save as PDF or as a picture, spell checking, split view
- Change how a site looks (Ctrl+Shift+S): click a part of the page and change its colours, size or font, hide it, or write CSS
  with a live preview. Saved per site
- A Hacker News reader

<img src="docs/pictures/hacker-news.png" width="900" alt="The Hacker News reader with story cards">

<img src="docs/pictures/style-editor.png" width="900" alt="The style editor beside a page, with the CSS it wrote">

### AI side panel

Ctrl+Shift+A opens a panel next to the page. It can show Claude, ChatGPT, Gemini, Mistral, DuckDuckGo, a model running on your
own computer, or any other address.

"Ask about page" copies the page's text into the chat's input field, and you decide whether to send it. This is disabled in
private tabs, and password fields are never read.

The panel also has notes, one general and one per site. There is an MCP server too, so AI tools can list, open and read tabs,
list a page's form fields with what they hold, and get a picture of what a page shows. Clicking, typing (rich-text editors and
lists of choices included) and giving a page files need a second permission. Both are off by default. Files can come only from
the home folder, never from hidden folders, and Platelet says which file went to which site.

<img src="docs/pictures/side-panel.png" width="900" alt="The side panel with an AI beside an article">

### Passwords and passkeys

- Bitwarden is built in and needs no extension. It fills logins and offers to save new ones
- A golden key in a login field shows that Bitwarden has a login for the site. One click fills it in
- Ctrl+Shift+K opens a window with every login of the vault. Search it by name, user or address, and copy a user name,
  password or one-time code. A password is only fetched from the vault when it is copied, and leaves the clipboard after
  30 seconds
- Passkeys from your Bitwarden vault, a USB security key, or your phone via QR code
- Passkeys also work inside embedded frames, if the site allows it

<img src="docs/pictures/passkey.png" width="900" alt="The card that asks before a passkey is used">

### Privacy

- HTTPS first. Platelet asks before it opens a page without encryption
- Cookies from other sites are blocked. You can allow them for a single site
- Protection against fingerprinting, at a normal and a strict level
- The lock icon shows what was blocked, and can delete everything a site has stored
- Private tabs, and an option to forget all sites when you close the browser, except the ones you choose
- Encrypted DNS, your own proxy, Global Privacy Control, tracking parameters removed from links
- VPN and proxy extensions. If their connection drops, Platelet does not connect without them
- Optional warnings about phishing sites, checked on your computer
- In the AppImage, page processes are sandboxed: no access to your files, the network, D-Bus or the display

<details>
<summary>Limits of the sandbox and of sync</summary>

The sandbox uses Landlock and seccomp and needs Linux 6.12 or newer to be complete. It is only there when the engine is built with `WEBKIT_ROOT`, as for the AppImage.

- Page processes may talk to the sound server.
- The engine for calls can reach the X11 display, where any program can watch the others, and read files in the home
  folder that are not hidden.
- WebKit's window and network processes are not sandboxed.
- The sync key and the WebDAV password are stored in a file only your user can read. Whoever runs the sync server can see how
  many files there are, their size and time, and could restore an older version.

Platelet has had no security audit. Blood calls itself early pre-alpha, and its cryptography and TLS are unaudited. The
WebKitGTK inside an AppImage is only as current as that AppImage.

Crash reports are off by default. Switch them on under `platelet://about`. A report then stays on your computer and holds the
versions, your system, desktop and graphics card, and the places in the code where it crashed. It holds no addresses, titles,
page contents or typed text. After a crash you can read it, and "Send" opens GitHub's form with that text filled in: GitHub
receives it then, and it is public once you submit the form.

There is no private way to report security problems yet. Please open an issue that only says you found one, without details, and
ask how to send it.

</details>

### Tabs and windows

- Several windows with the same tabs, for example one on each screen (`Ctrl+N`, up to four). Each has its own tab in front, and closing a window keeps its tabs
- Tabs on top or on either side, tab groups, pinned and private tabs, search through open tabs
- Install any site as an app with its own window and menu entry (command `app`)
- Close tabs automatically if you have not looked at them for a day, a week or a month (off by default)
- Workspaces: show one tab group at a time, with a shortcut to switch
- Containers: be signed in to the same site with several accounts, and choose which sites always open in which container
- Profiles: `platelet --profile work`
- Links from other programs can open in a small window first
- Look at a link in a small window with `Shift` and a click, or from its menu, and keep it as a tab if you want
- Rest the pointer on a tab to see its page
- The start page shows the pages you viewed last, and can be changed right there

### Mouse and keyboard

- Mouse gestures with the right button (off by default, can be changed)
- The side buttons of a mouse go back and forward
- Cards, menus, tabs and switches move into place; the settings can turn that off
- Two-finger swipe to go back and forward, on Wayland
- Autoscroll with the middle button (off by default)
- Command list with Ctrl+Shift+P, and your own shortcuts
- Input methods for Chinese, Japanese, Korean and others, through IBus or fcitx5
- Drop files from your file manager onto a page
- Sharp text at every screen scale, such as 125 %
- Screen readers such as Orca read the window and pages of the light engine. F7 puts a text caret into those pages
- A mode for Hyprland, Sway, i3 and similar: only the page and one status line, with Vim-like keys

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

### Themes

Platelet uses the colours of your KDE or GTK theme, including KDE colour schemes, libadwaita, pywal and matugen, and changes with
it. On KDE it also uses your font. You can pick your wallpaper as the source instead, one of fourteen themes, or a colour you pick. There are six skins that change the shapes.
You can export a look as one line of text to share it.

<table>
<tr>
<td width="50%"><img src="docs/pictures/look-sunset.png" width="100%" alt="The look page in the sunset theme, dark"></td>
<td width="50%"><img src="docs/pictures/look-solarized.png" width="100%" alt="The look page in the solarized theme, light, square corners, tabs at the side"></td>
</tr>
</table>

### Import, export and sync

Import from Firefox, Zen, Chrome, Chromium, Brave, Vivaldi and others: bookmarks, history, tabs and tab groups, search engines
and extensions. Passwords go into your Bitwarden vault. Logins can be copied for the sites you select,
including those that sites keep in page storage (`localStorage`). What sites keep in IndexedDB does not come along.

You can export bookmarks, history and tabs as files, and passwords as CSV.

Sync works through a shared folder (Syncthing for example) or a WebDAV server like Nextcloud. The data is encrypted with your
passphrase before it leaves your computer (Argon2id, AES-256-GCM).

<img src="docs/pictures/move.png" width="900" alt="The page for moving in, with what was found in another browser">

### Web push, WebGPU and blood:// sites

- Web push through [ntfy](https://ntfy.sh) or your own ntfy or autopush server (off by default)
- WebGPU for sites that need it
- `blood://` sites are small programs written in Blood that run in a sandbox

<details>
<summary>Privacy and memory use of web push</summary>

The service learns your internet address, when a message comes, how long it is and which server sent it. It cannot read
messages.

Push needs the engine for calls. It starts for each message, with some 200 MB for about half a minute. In between, one
small program waits, with 4 MB. Private tabs get no messages.

</details>

### Extensions

Some extensions made for Firefox or Chrome work, from `platelet://extensions` or the stores themselves. Dark Reader,
Violentmonkey, Stylus and Return YouTube Dislike work, for example. Extensions that block requests, like uBlock Origin, do not.

<details>
<summary>List of tested extensions</summary>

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

## Comparison

| | Platelet | Firefox | Brave | Vivaldi |
|:---|:---:|:---:|:---:|:---:|
| A lighter engine for ordinary pages | yes | no | no | no |
| Bitwarden | built in | extension | extension | extension |
| SponsorBlock | built in | extension | extension | extension |
| Ad blocker | built in | extension | built in | built in |
| Vertical tabs | yes | yes | yes | yes |
| Sync | own folder or WebDAV | Mozilla account | Brave's servers | Vivaldi account |

The others also run on Windows and macOS, support far more extensions, and have been tested by many more people.

<sub>As of December 2026. Sources: [Firefox](https://www.firefox.com/en-US/features/), [Brave](https://brave.com/features/), [Brave Sync](https://github.com/brave/brave-browser/wiki/Brave-Sync-v2), [Vivaldi](https://vivaldi.com/features/), [Bitwarden](https://bitwarden.com/help/getting-started-browserext/), [SponsorBlock](https://sponsor.ajay.app/)</sub>

## Benchmarks

Measured on a laptop with `bench/run.py`. The raw numbers are in [results.json](docs/benchmarks/results.json).

**In short:** Platelet uses the least memory and has its window and the page's title up first. Five tabs took 331 MB, against
554 MB in Chromium. With the full engine for every page and no sleeping tabs it was 454 MB.

**Where Platelet is behind:** heavy web apps. In Speedometer it scores 4.4, against 6.8 in Firefox and Zen and 7.6 in Chromium,
and those three had a video playing beside them when they were measured, so the real distance is larger. The memory and start
figures come from simple local test pages, not heavy websites.

<!-- benchmarks:start -->
Measured 2026-12-26 on a local machine, commit `e581c4d08c1a`, 3 rounds: Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz, 4 cores, 15.5 GB, TUXEDO OS, X server. Platelet 0.1.0-alpha.6, Firefox Mozilla Firefox 162.0.2, Zen Mozilla Zen 1.28b, Chromium Google Chrome for Testing 156.0.8078.4. The figures of the other browsers are from an earlier run on the same laptop, on 2026-12-26 beside commit `c0511e7a9dc1`. Bars are medians, lines and brackets the lowest and highest run.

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

</details>

<details>
<summary>Every figure as a table</summary>

Measured 2026-12-26 on a local machine, commit `e581c4d08c1a`, 3 rounds: Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz, 4 cores, 15.5 GB, TUXEDO OS, X server. Platelet 0.1.0-alpha.6, Firefox Mozilla Firefox 162.0.2, Zen Mozilla Zen 1.28b, Chromium Google Chrome for Testing 156.0.8078.4. The figures of the other browsers are from an earlier run on the same laptop, on 2026-12-26 beside commit `c0511e7a9dc1`. Bars are medians, lines and brackets the lowest and highest run.

**Memory (MB)**

| | 1 tab, loaded | 1 tab, 1 min | 5 tabs, loaded | 5 tabs, 1 min |
|---|---:|---:|---:|---:|
| Platelet | 186 (185–186) | 186 (185–186) | 331 (331–332) | 331 (331–332) |
| Platelet, tabs never sleep | 185 (185–186) | 185 (185–186) | 332 (331–332) | 332 (331–332) |
| Platelet, full engine only | 476 (408–484) | 308 (308–311) | 462 (458–464) | 319 (314–321) |
| Platelet, full engine, no sleep | 482 (469–486) | 315 (308–317) | 458 (457–469) | 454 (453–466) |
| Firefox | 646 (641–665) | 605 (603–607) | 634 (632–636) | 667 (666–679) |
| Zen | 704 (703–705) | 651 (642–655) | 863 (858–865) | 878 (874–884) |
| Chromium | 510 (502–510) | 484 (477–484) | 600 (597–600) | 554 (554–558) |

**Time (ms)**

| | First window | Page title |
|---|---:|---:|
| Platelet | 674 (668–683) | 821 (817–829) |
| Platelet, tabs never sleep | 781 (651–1,117) | 953 (795–1,290) |
| Platelet, full engine only | 859 (794–944) | 1,747 (1,592–1,831) |
| Platelet, full engine, no sleep | 866 (802–1,430) | 1,768 (1,664–2,232) |
| Firefox | 2,051 (2,033–2,248) | 3,155 (3,081–3,257) |
| Zen | 2,321 (2,091–2,393) | 4,260 (4,085–4,556) |
| Chromium | 1,490 (1,227–2,592) | 1,810 (1,529–3,028) |

**Speedometer 3**

| | Score |
|---|---:|
| Platelet | 4.4 (4–4.6) |
| Platelet, light pages left light | 4.5 (4.3–4.9) |
| Firefox | 6.8 (6.8–7.5) |
| Zen | 6.8 (6.6–6.8) |
| Chromium | 7.6 (7.5–8.4) |

</details>

<details>
<summary>How it is measured</summary>

`bench/run.py` does it, on a laptop. Firefox, Zen and Chromium were measured with
a YouTube video playing in another browser all the while, and Platelet later the same day without one. That makes their times
and scores look worse beside Platelet's than they are; memory hardly depends on it. Every run has a fresh
profile, and the order of the browsers changes from round to round. The test pages are five local ones written by
`bench/pages.py`, each on a loopback address of its own so that every tab is a site of its own.

- Memory is PSS summed over the whole process tree, so that shared memory is counted once. Hemoglobin seals
  the processes of its pages, and nobody may read how their memory is shared, so they count in full (RSS).
- Platelet puts background tabs to sleep after about 30 seconds, and their pages leave memory. That is part of
  the result, so the figures are given with sleep and without. Firefox, Zen and Chromium run as they come.
- "Full engine only" makes Platelet use WebKitGTK for the test pages; otherwise it picks for itself, and
  these pages go to Hemoglobin.
- It ran on a KDE desktop of its own that is not shown on the screen, drawn by the laptop's NVIDIA GeForce
  940MX, the same for all browsers. The driver's part in memory differs from card to card.
- Speedometer 3.1 runs from a copy on the laptop, in a run of its own after the other figures. In Platelet it opens in
  Hemoglobin. Platelet shows light pages dark unless you turn that off, which costs speed on pages that change
  all the time, so its score is given with and without. Chromium runs without its
  sandbox, which Ubuntu refuses to this build.
- The page's title in the window is not the same as the page being drawn completely.
- The downloads are not alike: Platelet's AppImage carries WebKitGTK with it and leaves out the engine for
  calls (124 MB, fetched when first wanted); Firefox, Zen and Chromium use more libraries of the system.
- The Chromium here is Google's "Chrome for Testing" build.

</details>
<!-- benchmarks:end -->

## Building

To build it yourself instead of [downloading it](#download), you need Linux on x86-64, the [Blood compiler](https://blood-lang.org) 0.0.23, clang 19 or newer,
[wgpu-native](https://github.com/gfx-rs/wgpu-native) v29 and the headers of WebKitGTK 4.1.


```sh
git clone https://github.com/taynotfound/platelet
cd platelet
blood build platelet.main -o platelet
engine/build.sh engine
PLATELET_ENGINE=$PWD/engine ./platelet
```

This uses your system's WebKitGTK and has no sandbox around pages.

<details>
<summary>All dependencies, sandbox, AppImage and tests</summary>

You also need the headers of libsoup 3, OpenSSL, libgcrypt, SQLite, Wayland, xkbcommon, xcb, fontconfig, FreeType, HarfBuzz
and D-Bus. [ci.yml](.github/workflows/ci.yml) lists the Ubuntu packages and all steps.

**With the sandbox**

    CC=clang WEBKIT_ROOT=/path/to/webkit/usr engine/build.sh OUT_FOLDER

`WEBKIT_ROOT` is an unpacked `libwebkit2gtk-4.1` tree, made relocatable by `engine/relocate.py`. The script changes that
tree, so use a copy and never your system's own. Start Platelet with `PLATELET_ENGINE=OUT_FOLDER`.

**The AppImage**

    pack/appimage.sh BROWSER ENGINE_FOLDER WGPU_LIBRARY APPIMAGETOOL RUNTIME OUT

`ENGINE_FOLDER` is what `engine/build.sh` made, plus the `.js` and `.sh` files of `engine/`, `engine/media/`, and a link
`usr` to the WebKit tree. The result needs a glibc at least as new as the one it was packed on. It takes the graphics
libraries from the system: libEGL, libgbm, libdrm, Vulkan or OpenGL, and libX11 or libwayland-client. `pack/check.py` opens pages
with the finished file; run it on a computer without the build dependencies. A program built by hand
remembers the folders it found its libraries in: before handing one to somebody else, build it where those paths say
nothing about you.

**Tests**

    blood check app --all-errors
    blood test app/NAME_tests.blood

`engine/tests` holds the tests of the engines and helpers.

**Where things are:** `app/` is the browser, `engine/` the engines and helpers, `pkg/` Blood's own UI packages with
`pkg/ui/linux` changed, `bench/` the benchmarks, `sites/hello` an example of a `blood://` site.

</details>

**Making a release:** raise `VERSION` in `app/update.blood`, describe the changes in `.github/release-notes.md`, and push both to `main`. GitHub then builds and tests the packages for Linux and Windows and keeps them as a draft. No tag and no build on your own computer is needed. The owner tries the draft and publishes it on GitHub, which also makes the tag.

## Known problems

- The light engine is young. Some pages look or work differently there; the button in the address bar opens them in WebKit.
- A sign-in comes along when a site opens in a tab, not when a link inside a page that is already open leads to it. A
  reload of the site in a new tab brings it.
- Dark mode for every site costs time in heavy web apps, so it is off there unless you turn it on in the settings.
- Extensions do not work if they block requests or need a program outside the browser.
- The calls engine has no extensions.
- With a proxy, pages that would use the light engine open in WebKit, and `blood://` sites do not load.
- Touch screens have only been tried with simulated fingers, on Wayland and in the full engine. On X11 a touch counts as a mouse.
- Screen readers cannot read pages in the full engine or the calls engine yet.
- Text fields in notifications, for answering right there, are missing.
- The Windows version is a first test and lacks a lot, see the notes of its release. There is none for macOS. The updater asks before it fetches anything, and only works in the AppImage.
- A crash of a single page in the engine for calls leaves no report.

These are finished but have only been tested with simulated devices or test servers: USB security keys, passkeys by phone,
sync with Nextcloud, public push services. Netflix, calls on Meet or Teams and VPN extensions that need an account have not been
tested with a real account.

See the [roadmap](ROADMAP.md) for what is planned.

## AI use

The code is written by AI (Claude) and directed by Tay März. For this testing alpha it has not been fully reviewed by a person yet. Details are in [AI-DECLARATION.md](AI-DECLARATION.md).

## Licence and credit

Made by Tay März ([taymaerz.de](https://taymaerz.de)).

The source is available, but the [licence](LICENSE) is not an open source licence. You may use and change Platelet for free, and
share changed versions under a different name, with credit and source code, but not commercially.
Sharing unchanged copies is not allowed.

Licences of the libraries used are in [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES).
