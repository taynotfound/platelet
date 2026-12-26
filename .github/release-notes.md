> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**To start it:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs Linux on x86-64 with glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**New since 0.1.0-alpha.5:**

- A click on a tab switches to it again
- Films no longer freeze the page when they come into sight, and use much less of the processor where the graphics card can draw them
- The pointer hides over a film that fills the screen, and pages can show a hand, a cross and other pointers
- Pages glide under the mouse wheel in both engines
- A golden key in a login field shows that Bitwarden has a login for the site. One click fills it in
- With more than ten logins for a site, "Show more" opens a window with the rest and a search
- Double clicks reach pages again
- The arrow keys, Enter and Escape work in lists and menus of a page
- What you type right after Ctrl+F goes into the find field
- The setup asks whether Platelet should be the default browser and be pinned to the task bar. The settings have the same switches
- Extensions that load their code as modules work, for example Control Panel for YouTube
- Preparing the ad blocking rules no longer slows everything else down
- A click on a notification opens the page it came from
- Ctrl+N opens another window, Ctrl+Shift+R reloads, and Alt+D and F6 go to the address
- Files on your computer open when you type where they are, and lists that open for a search take what you type
- Films fill the screen on every site, not only on the large ones, and open by their own address
- Printing into a file suggests your downloads folder and says where the file is
- Narrow windows leave room for the address
- Alt+P moves a film into the small window, as the list of commands says
- Files dropped onto a page arrive every time
- A new profile can be named right in the list of commands

From 0.1.0-alpha.2 or later, Platelet offers this version by itself. From 0.1.0-alpha.1, download it by hand once.

Heavy web apps are still much slower than in Firefox or Chromium. [The figures](https://github.com/taynotfound/platelet#benchmarks) are from 0.1.0-alpha.2.

**What helps most:** protected video such as Netflix, calls with other people, security keys and phone passkeys, touch screens, your own Bitwarden login, and any site that looks wrong. [Report a problem](https://github.com/taynotfound/platelet/issues/new/choose).

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of the libraries inside the AppImage, as their licences ask. You do not need it to use Platelet.
