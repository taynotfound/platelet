> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**On Linux:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs x86-64 and glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**On Windows (first test version):** download `Platelet-windows-x64.zip`, unpack all of it, and open `platelet.exe`. It is meant for 64-bit Windows 10 and 11. The program is not signed, so Windows will probably warn about an unknown publisher: "More info", then "Run anyway". So far it has only run on a test machine without a real graphics card, so please report how it goes on yours.

**New since 0.1.0-alpha.9**, on Linux:

- **Sign-ins come along between engines.** A site that opens in another engine has the sign-in from the engine that showed it last
- **A window for all your Bitwarden logins.** `Ctrl+Shift+K` searches them as you type and copies a user name, password or code. A copied password leaves the clipboard after 30 seconds
- **Less work for lively pages in the light engine.** On a page with 80 small pulsing dots it needs about a third of the processor time it did. Applications built with newer tools open sooner, and consoles such as those of game server panels cost less to draw
- AI assistants connected over MCP can type into rich-text editors, choose from lists, upload files you name and look at a picture of a page
- Fixed: tabs went to sleep although "Let tabs sleep" was off
- Fixed: "Back" lost its pages when a tab changed engine
- Fixed: DuckDuckGo results, and other strict sites, stayed white in dark mode
- Fixed: hiding one row of a list hid all of them, for example every title on Hacker News
- Fixed: reader view showed only the references of long Wikipedia articles
- Peek windows have a close button and one for their sound
- Bookmarks can be renamed and their address changed. Downloads are still listed after a restart. The menu of a tab can close those to its right
- Tabs that do not fit in the row are counted, and narrow tabs keep their titles

**New in 0.1.0-alpha.9**, on Linux:

- **YouTube with the ad blocker.** YouTube could hold a video back when ads were blocked: sound without a picture, and "Something went wrong". Platelet now asks for videos in a way that comes without ads. It worked in our tests, with and without a login, but YouTube changes such things often. If it fails, choose "Allow or block ads on this site" in the commands (`Ctrl+Shift+P`), and please report it
- Fixed: "Back" from a second YouTube video could lead to the start page, and not to the first video. The same went for other sites that change their address without loading a page

From 0.1.0-alpha.2 or later, Platelet offers this version by itself on Linux. From 0.1.0-alpha.1, download it by hand once.

**Known limits:** the light engine is young. If a page looks wrong, click "Light" beside the address to open it in WebKit, and please report it. Private tabs, containers, a proxy and your own DNS server always use WebKit. So do printing, link letters, split view and reading a page in the AI side panel.

**Not on Windows yet:** extensions, Bitwarden, sync, reader view, SponsorBlock, saving as PDF, sites as apps, Netflix and other protected video, unloading of tabs, and automatic updates. Sites open in Chromium there, not in WebKit or Hemoglobin. Sound, downloads and YouTube have not been tried on Windows yet.

[Report a problem](https://github.com/taynotfound/platelet/issues/new/choose)

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of Hemoglobin, of the libraries inside the AppImage, and of FFmpeg in the Windows version, as their licences ask. You do not need it to use Platelet.
