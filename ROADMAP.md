# Roadmap

## During the testing alpha

Speed and memory come first, then the gaps listed under [known problems](README.md#known-problems):

- What testers report. [Problems go here](https://github.com/taynotfound/platelet/issues/new/choose)
- Tests with real hardware and accounts: security keys, passkeys by phone, Netflix, calls, Nextcloud, public push services
- A complete review of the code by a person

## Next

- Touch screens, tried on real ones
- Screen readers in pages of the full engine
- Extensions in the calls engine
- Several windows, tried on several real screens
- Dark pages without the loss of speed on pages that change all the time
- Pages handed to the window inside the graphics card, not copied through memory. On a laptop from 2017, films with 60 pictures a second reach
  the full screen at about 45 on YouTube, and the copies are part of why

## Later

- Windows: what is still missing there, among it extensions, Bitwarden, sync, tabs that unload, and updates
- Claude's browser extension. It controls pages through `chrome.debugger`, which WebKit does not have, so those parts would have
  to be rebuilt. Until then, `platelet --mcp` lets Claude Code read tabs and, with your permission, click and type.

## Not planned

- Extensions that block or change requests, like uBlock Origin. WebKit has no interface for them.
- Signing in to Firefox Sync. Mozilla only allows its own apps. Platelet has its own sync, and can import the tabs that Firefox
  Sync stored on your computer.
