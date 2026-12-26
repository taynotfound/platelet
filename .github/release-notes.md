> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**To start it:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs Linux on x86-64 with glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**New since 0.1.0-alpha.2:**

- Touch screens, on Wayland: tap, long press for the menu, scrolling that runs on, and pinching to zoom. So far this has only been tried with simulated fingers, so please tell us how it does on a real screen
- Pages with many embedded frames load with less work: a new frame took about 70 ms in our test and now takes about 30 ms. An ad that is part of an embedded page may stay visible because of this; ads from blocked addresses still do not load. If you have used Platelet before, this comes with the next refresh of the filter lists, within a week

From 0.1.0-alpha.2, Platelet offers this version by itself. From 0.1.0-alpha.1, download it by hand once.

Heavy web apps are still much slower than in Firefox or Chromium. [The figures](https://github.com/taynotfound/platelet#benchmarks) are from 0.1.0-alpha.2.

**What helps most:** protected video such as Netflix, calls with other people, security keys and phone passkeys, touch screens, your own Bitwarden login, and any site that looks wrong. [Report a problem](https://github.com/taynotfound/platelet/issues/new/choose).

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of the libraries inside the AppImage, as their licences ask. You do not need it to use Platelet.
