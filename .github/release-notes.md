> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**To start it:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs Linux on x86-64 with glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**New since 0.1.0-alpha.5:**

- **A new light engine.** Ordinary pages are now drawn by [Hemoglobin](https://github.com/G-man3207/Hemoglobin) by Gustaf Ekfeldt, with their scripts, logins and full design. On our test pages five tabs took 331 MB, against 554 MB in Chromium and 667 MB in Firefox, and the Speedometer score went from 2.1 to 4.4 ([how that was measured](https://github.com/taynotfound/platelet#benchmarks)). YouTube and heavy web apps such as Google Docs or Discord stay in WebKit
- **One login in every engine.** Cookies and what a page has stored come along when you change the engine with the button beside the address
- A menu beside the address: new tab, bookmarks, history, downloads, passwords, extensions, zoom, print, settings
- Open files with Ctrl+O, from the file manager, or with `platelet page.html`
- Zoom with Ctrl and the wheel. A button beside the address says when a page is not at 100 %, and a click puts it right
- The domain stands out in the address, and the loading line sits in the tab
- Platelet's own logo in the title bar on Wayland
- Dark mode is off in heavy web apps, where it cost a lot of speed. The settings turn it on again
- Ctrl+N opens a second window, and notifications can be clicked
- Fixed: keys that went nowhere right after a tab was closed, films that turned the screen black, local files that ended up in the search

From 0.1.0-alpha.2 or later, Platelet offers this version by itself. From 0.1.0-alpha.1, download it by hand once.

**Known limits:** the light engine is young, and its background tabs do not go to sleep yet. If a page looks wrong, click "Light" beside the address to open it in WebKit, and please report it. Private tabs, containers, a proxy and your own DNS server always use WebKit. So do printing, link letters, split view and reading a page in the AI side panel.

[Report a problem](https://github.com/taynotfound/platelet/issues/new/choose)

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of Hemoglobin and of the libraries inside the AppImage, as their licences ask. You do not need it to use Platelet.
