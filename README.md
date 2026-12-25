<div align="center">

<img src="pack/platelet.svg" width="96" alt="">

# Platelet

**The browser that only brings out the big engine when a page needs it.**

A small Material 3 browser for Linux, written in [Blood](https://blood-lang.org/). Text pages are drawn by its
own light engine; WebKit and Chromium start only for the pages that call for them.

[Quick start](#quick-start) · [Benchmarks](#benchmarks) · [All features](docs/features.md) · [What does not work yet](#what-does-not-work-yet)

<img src="docs/pictures/side-tabs.png" width="900" alt="Platelet with tabs at the side, showing the Wikipedia article about platelets">

</div>

## Quick start

There is no release to download yet, so you build it. You need Linux on x86-64, the
[Blood compiler](https://blood-lang.org) 0.0.23, clang, wgpu-native and the WebKitGTK 4.1 headers;
[docs/building.md](docs/building.md) has the full list.

```sh
blood build platelet.main -o platelet
engine/build.sh engine
PLATELET_ENGINE=$PWD/engine ./platelet
```

This quick way uses your system's WebKitGTK, **leaves out the cage around pages**, and has not been tried on a
clean machine. The AppImage has the cage: [docs/building.md](docs/building.md) shows how to build it.

## Three engines, picked for each site

<table>
<tr>
<td width="50%">

**Reading should not cost a whole web engine.** Simple pages are drawn by Platelet's own light engine.
Pages that need scripts go to WebKitGTK, which is only started when the first such page is opened.

Video calls and protected films, which WebKitGTK cannot do, go to a Chromium used for nothing else
(castLabs' build of Electron, with Google's Widevine). It is not part of the package: Platelet offers to
fetch it, 124 MB, when a site first needs it.

Platelet picks for every site, and the button in the address bar changes it.

</td>
<td width="50%"><img src="docs/pictures/light-engine.png" alt="blood-lang.org drawn by the light engine"></td>
</tr>
<tr>
<td>

**The full web when you want it.** The same button shows which engine is at work.

</td>
<td><img src="docs/pictures/full-engine.png" alt="A Wikipedia article in the full engine"></td>
</tr>
</table>

## Light on your machine

Engines quit when no tab needs them. Pages in the background leave memory after about half a minute and come
back, with their history and scroll position, when you pick them again. Pinned tabs, tabs playing sound and
sites that may send notifications stay awake. How that compares is for the [benchmarks](#benchmarks) to say.

## Hacker News, as it should read

<table>
<tr>
<td width="50%">

A reader of its own, with story cards and threads that fold, drawn without starting a web engine.

</td>
<td width="50%"><img src="docs/pictures/hacker-news.png" alt="The Hacker News reader with story cards"></td>
</tr>
</table>

## Make it yours

Tabs on top or at either side, six skins, fourteen themes or a colour of your own, or colours taken from your
wallpaper. A look is one line of text you can keep and share.

<table>
<tr>
<td width="50%"><img src="docs/pictures/look-sunset.png" alt="The look page in the sunset theme, dark"></td>
<td width="50%"><img src="docs/pictures/look-solarized.png" alt="The look page in the solarized theme, light, square corners, tabs at the side"></td>
</tr>
</table>

## Everything from the keyboard

<table>
<tr>
<td width="50%">

**One list of all commands**, on Ctrl+Shift+P. Keys of your own go into one small file.

</td>
<td width="50%"><img src="docs/pictures/commands.png" alt="The command list over a page"></td>
</tr>
<tr>
<td>

**A window manager mode** for Hyprland, Sway, i3 and friends: the page, one line, and letters as keys.
`platelet --do` steers the running browser from your own key bindings.
[How it works](docs/window-manager.md).

</td>
<td><img src="docs/pictures/window-manager.png" alt="Window manager mode: a dark page above one line"></td>
</tr>
<tr>
<td>

**Two tabs side by side.**

</td>
<td><img src="docs/pictures/split.png" alt="Wikipedia and blood-lang.org side by side"></td>
</tr>
</table>

## Already in the box

<table>
<tr>
<td width="50%">

- Ad and tracker blocking (EasyList, EasyPrivacy, your own rules), YouTube's video ads included
- Dark mode on every site, by Dark Reader
- SponsorBlock, and a calmer YouTube
- Bitwarden sign-ins, without its command line program
- Encrypted DNS, Global Privacy Control, tracking tags cut from links
- Page processes in a [cage](docs/security.md): no files, no network of their own, no D-Bus
- Moving in from Firefox, Zen, Chrome, Vivaldi and the like: bookmarks, history, tabs with their groups,
  passwords, sign-ins, and Simple Tab Groups. Moving out as well
- Your computers in step through a folder or a WebDAV server, sealed with a passphrase
- Profiles, tab groups, private tabs, reader view, saving as PDF
- An MCP server for AI tools, off until you switch it on
- Some Firefox and Chrome [extensions](EXTENSIONS.md)

No account, no sign-up, no telemetry. [The whole list](docs/features.md).

</td>
<td width="50%"><img src="docs/pictures/start.png" alt="The start page"></td>
</tr>
</table>

## Side by side with others

| | Platelet | Firefox | Brave | Vivaldi |
|---|---|---|---|---|
| Ad and tracker blocking built in | yes | [through add-ons](https://www.firefox.com/en-US/features/adblocker/) | [yes](https://brave.com/shields/) | [yes](https://vivaldi.com/features/ad-blocker/) |
| Tabs at the side | yes | [yes](https://www.firefox.com/en-US/features/vertical-tabs/) | [yes](https://brave.com/features/) | [yes](https://vivaldi.com/features/tab-management/) |
| Picture-in-picture | not yet | [yes](https://www.firefox.com/en-US/features/picture-in-picture/) | | |
| Extensions | some | [yes](https://www.firefox.com/en-US/features/) | [Chrome Web Store](https://brave.com/features/) | [Chrome's](https://vivaldi.com/features/) |
| Windows and macOS | no | [yes](https://www.firefox.com/en-US/features/) | [yes](https://brave.com/download/) | [yes](https://vivaldi.com/download/) |
| Releases you can just download | not yet | [yes](https://www.firefox.com/en-US/browsers/desktop/) | [yes](https://brave.com/download/) | [yes](https://vivaldi.com/download/) |

Links are where each entry was checked, in December 2026. An empty cell was not checked.

## Benchmarks

Memory, start time and size, measured against Firefox and Chromium by a
[workflow](.github/workflows/benchmark.yml) anyone can read. Details, method and every figure:
[docs/benchmarks](docs/benchmarks/README.md).

<!-- benchmarks:start -->
**No figures yet.** The hatched bars are placeholders, not measurements. The numbers will come from the benchmark workflow on GitHub.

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

| | 1 tab, 1 min (MB) | 5 tabs, 1 min (MB) | First window (ms) |
|---|---:|---:|---:|
| Platelet | – | – | – |
| Platelet, tabs never sleep | – | – | – |
| Firefox | – | – | – |
| Chromium | – | – | – |
<!-- benchmarks:end -->

## In the works

Not in Platelet today:

- Updates through GitHub releases

More in the [roadmap](ROADMAP.md).

## What does not work yet

- **The light engine shows far less of a page's design** than a full web engine, and can show hidden text twice.
- Netflix opens and a Widevine test film plays, but a film on Netflix itself was never tried, nor a call with
  another person on Meet or Teams, nor a real camera.
- Extensions that stop requests as they happen (such as uBlock Origin), that need a program outside the browser,
  or that load modules do not work. The Claude extension does not work.
- The engine for calls runs no extensions, has no `window.prompt()` and no location.
- With a proxy, pages of the light engine load in the full one and Blood sites do not load at all.
- No Windows or macOS version.

The longer account is in [SURVEY.md](SURVEY.md).

## How it was made

Platelet is written in Blood, a young language that calls itself early pre-alpha, around WebKitGTK, wgpu and
Electron. It is written with AI agents (Claude) doing
the programming; its author directs them, and reviews and approves all of the code before it goes live. Who did what is
in the [AI declaration](AI-DECLARATION.md).

## Licence

Platelet is by [Tay März](https://taymaerz.de).

**Source available, not open source.** You may use, read and change Platelet for free. Changed copies may be
passed on, not for money, with credit and with their source. Unchanged copies may not be passed on. The exact
terms are in [LICENSE](LICENSE), still a draft. Third party parts keep their own licences:
[THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES).
