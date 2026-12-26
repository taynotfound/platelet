> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**To start it:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs Linux on x86-64 with glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**New since 0.1.0-alpha.3:**

- A page that crashes is loaded again by itself once, and the tab keeps its address. Before, "Try again" could load nothing
- Crash reports and diagnostics, off by default and kept on your computer. "Keep crash reports" is on the About page. If a page or Platelet crashes for you, a report helps us a lot
- Several windows show the same tabs, for example one on each screen
- Moving in from another browser can bring your logins along, for the sites you pick
- Animations for cards, menus, tabs and switches. The settings can turn them off
- The side buttons of a mouse go back and forward
- Pages out of sight stop drawing: a busy background tab went from 27 % of a processor core to 1 % in our test. Sound goes on
- Notifications can have buttons
- In the engine for calls: spell checking with the dictionaries of your system, location if you allow it, and `prompt()`. Letters such as "ü" no longer end up in the wrong place on busy pages

From 0.1.0-alpha.2 or later, Platelet offers this version by itself. From 0.1.0-alpha.1, download it by hand once.

Heavy web apps are still much slower than in Firefox or Chromium. [The figures](https://github.com/taynotfound/platelet#benchmarks) are from 0.1.0-alpha.2.

**What helps most:** protected video such as Netflix, calls with other people, security keys and phone passkeys, touch screens, your own Bitwarden login, and any site that looks wrong. [Report a problem](https://github.com/taynotfound/platelet/issues/new/choose).

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of the libraries inside the AppImage, as their licences ask. You do not need it to use Platelet.
