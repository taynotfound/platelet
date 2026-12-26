> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**To start it:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs Linux on x86-64 with glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**New since 0.1.0-alpha.1:**

- Platelet looks once a day for a newer version and installs it when you say so. You can turn that off on `platelet://about`. Download this version by hand once; the next ones come by themselves
- The full engine takes far less memory: 487 MB for five test pages with no tab asleep, where Chromium takes 554 MB
- Pages use the graphics card only where they need it, and heavy animations start on it after a few seconds
- Pages made dark cost less processor time
- Short pages with a button that needs a script now open in the full engine. Their buttons did nothing before

Heavy web apps are still much slower than in Firefox or Chromium. [The figures](https://github.com/taynotfound/platelet#benchmarks).

**What helps most:** protected video such as Netflix, calls with other people, security keys and phone passkeys, your own Bitwarden login, and any site that looks wrong. [Report a problem](https://github.com/taynotfound/platelet/issues/new/choose).

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of the libraries inside the AppImage, as their licences ask. You do not need it to use Platelet.
