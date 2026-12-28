> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**On Linux:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs x86-64 and glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**On Windows (first test version):** download `Platelet-windows-x64.zip`, unpack all of it, and open `platelet.exe`. It is meant for 64-bit Windows 10 and 11. The program is not signed, so Windows will probably warn about an unknown publisher: "More info", then "Run anyway". So far it has only run on a test machine without a real graphics card, so please report how it goes on yours.

**New since 0.1.0-alpha.8**, on Linux:

- **YouTube with the ad blocker.** YouTube could hold a video back when ads were blocked: sound without a picture, and "Something went wrong". Platelet now asks for videos in a way that comes without ads. It worked in our tests, with and without a login, but YouTube changes such things often. If it fails, choose "Allow or block ads on this site" in the commands (`Ctrl+Shift+P`), and please report it
- Fixed: "Back" from a second YouTube video could lead to the start page, and not to the first video. The same went for other sites that change their address without loading a page

**New in 0.1.0-alpha.8**, most of it in the engines for Linux:

- **Much less work for the processor.** On our laptop YouTube in full screen went from 251 % to about 90 % of a processor thread for the whole system, in a window from 172 % to about 60 %, and a page that stands still from 58 % to about 10 %. Firefox still needs less for YouTube in a window (39 to 44 %)
- Pages with videos move from the light engine to the full one, which unpacks them on the graphics chip. A video you start yourself is not interrupted: the site opens there on the next page or reload
- YouTube plays sharper videos, and has autoplay on by default
- YouTube no longer notices the ad blocker by one of its probes. We do not know yet whether its warning stays away for everybody
- Videos and songs go on where they were stopped
- Media keys and the desktop's player steer videos and songs
- A reading list: `Ctrl+Shift+Y` keeps a page for later, `Ctrl+Shift+L` opens the list
- Save a picture of a whole page, from the menu
- Fixed: pages in the light engine that went blank some seconds after a page in the full engine
- Fixed: tabs that flipped back and forth without end after quick clicks on the engine button
- Fixed: dark mode kept some pages busy without end, drew frames around everything, and froze late on big pages

From 0.1.0-alpha.2 or later, Platelet offers this version by itself on Linux. From 0.1.0-alpha.1, download it by hand once.

**Known limits:** the light engine is young. If a page looks wrong, click "Light" beside the address to open it in WebKit, and please report it. Private tabs, containers, a proxy and your own DNS server always use WebKit. So do printing, link letters, split view and reading a page in the AI side panel.

**Not on Windows yet:** extensions, Bitwarden, sync, reader view, SponsorBlock, saving as PDF, sites as apps, Netflix and other protected video, unloading of tabs, and automatic updates. Sites open in Chromium there, not in WebKit or Hemoglobin. Sound, downloads and YouTube have not been tried on Windows yet.

[Report a problem](https://github.com/taynotfound/platelet/issues/new/choose)

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of Hemoglobin, of the libraries inside the AppImage, and of FFmpeg in the Windows version, as their licences ask. You do not need it to use Platelet.
