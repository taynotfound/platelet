# Roadmap

## In progress

- Containers and workspaces
- Screen reader support
- Input methods for Chinese, Japanese and Korean
- Dragging files into pages, touch, sharp pages on HiDPI screens
- Newer WebKit, and replacing outdated engines automatically
- Downloads that survive when an engine is stopped

## Before the first release

- Benchmarks
- Tests with real hardware and accounts: security keys, passkeys by phone, Netflix, calls, Nextcloud, public push services
- Updates through GitHub releases

## Later

- Windows, using WebView2, once the Linux version is complete
- Claude's browser extension. It controls pages through `chrome.debugger`, which WebKit does not have, so those parts would have
  to be rebuilt. Until then, `platelet --mcp` lets Claude Code read tabs and, with your permission, click and type.

## Not planned

- Extensions that block or change requests, like uBlock Origin. WebKit has no interface for them.
- Signing in to Firefox Sync. Mozilla only allows its own apps. Platelet has its own sync, and can import the tabs that Firefox
  Sync stored on your computer.
