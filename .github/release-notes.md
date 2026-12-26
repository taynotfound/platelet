> [!WARNING]
> **This is a public testing alpha.** Expect bugs and crashes, and keep your usual browser installed. Platelet has had no security audit and its code has not been fully reviewed by a person yet.

**To start it:** download `Platelet-x86_64.AppImage`, run `chmod +x Platelet-x86_64.AppImage`, and open it. It needs Linux on x86-64 with glibc 2.39 or newer (Ubuntu 24.04, Fedora 40, current Arch).

**New since 0.1.0-alpha.4:**

- Pages that use WebGL, such as Proton's sign-in, crashed on some computers, for example with an AMD and an NVIDIA card. A crash report showed why: the graphics driver gave a drawing context that did not answer. Platelet now copes with that, tries the other driver, and turns WebGL off only if neither works. We rebuilt the fault to test this; if a page still crashes for you, please send a report
- With dark pages on, light sites no longer flash white while they load
- Menus, cards and the command list pop out of their place, and the setup comes in piece by piece. The settings can turn animations off

From 0.1.0-alpha.2 or later, Platelet offers this version by itself. From 0.1.0-alpha.1, download it by hand once.

Heavy web apps are still much slower than in Firefox or Chromium. [The figures](https://github.com/taynotfound/platelet#benchmarks) are from 0.1.0-alpha.2.

**What helps most:** protected video such as Netflix, calls with other people, security keys and phone passkeys, touch screens, your own Bitwarden login, and any site that looks wrong. [Report a problem](https://github.com/taynotfound/platelet/issues/new/choose).

`SHA256SUMS` has the checksums. `library-sources.tar` holds the sources of the libraries inside the AppImage, as their licences ask. You do not need it to use Platelet.
