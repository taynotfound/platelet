> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**On Linux:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs x86-64 and glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**On Windows (first test version):** download `Platelet-windows-x64.zip`, unpack all of it, and open `platelet.exe`. It is meant for 64-bit Windows 10 and 11. The program is not signed, so Windows will probably warn about an unknown publisher: "More info", then "Run anyway". So far it has only run on a test machine without a real graphics card, so please report how it goes on yours.

**New since 0.1.0-alpha.6:**

- **A first version for Windows.** What it lacks is listed below
- **Half-watched videos stay.** A tab with a video stopped midway is no longer unloaded, so you keep your place. You can also choose sites that never unload, in the settings or in a tab's menu
- A moon on a tab's icon shows that it is unloaded
- Rest the pointer on a tab to look into it
- Look at a link in a small window: `Shift` and a click, or from the link's menu
- The start page shows the pages you viewed last, and can be changed right there
- Tabs in the light engine are unloaded in the background too, and come back at the same place
- The light engine no longer flashes white before a dark page
- A YouTube tab takes about a quarter less memory: about 600 MB in place of 785 on our laptop
- Settings open in a tab of their own, and the built-in tools are listed under Extensions
- The desktop's own title bar can be switched off
- Fixed: autoplay on YouTube. The next video did not start after the last part of one was skipped as a sponsor segment, or when a silenced video ended out of view
- Fixed: pages that stayed blank after the engine changed or the window got another size

From 0.1.0-alpha.2 or later, Platelet offers this version by itself on Linux. From 0.1.0-alpha.1, download it by hand once.

**Known limits:** the light engine is young. If a page looks wrong, click "Light" beside the address to open it in WebKit, and please report it. Private tabs, containers, a proxy and your own DNS server always use WebKit. So do printing, link letters, split view and reading a page in the AI side panel.

**Not on Windows yet:** extensions, Bitwarden, sync, reader view, SponsorBlock, saving as PDF, sites as apps, Netflix and other protected video, unloading of tabs, and automatic updates. Sites open in Chromium there, not in WebKit or Hemoglobin. Sound, downloads and YouTube have not been tried on Windows yet.

[Report a problem](https://github.com/taynotfound/platelet/issues/new/choose)

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of Hemoglobin, of the libraries inside the AppImage, and of FFmpeg in the Windows version, as their licences ask. You do not need it to use Platelet.
