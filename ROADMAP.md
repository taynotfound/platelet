# Roadmap

## Biggest feature: the Claude extension works in Platelet

Asked for on 2026-12-25, to be built later. Goal: Anthropic's browser extension (Claude in Chrome)
installs in Platelet and can do its job: read pages, click, type, and move between tabs.

Looked at on 2026-12-25, version 1.0.124 from Chrome's store (id fcoeoabgfenejglbffodgkkbkcdhcgfn):

- Permissions: `sidePanel`, `debugger`, `tabs`, `tabGroups`, `scripting`, `nativeMessaging`, `offscreen`, `identity`,
  `webNavigation`, `declarativeNetRequestWithHostAccess`, `downloads`, `alarms`, `idle`, `favicon`, all sites and more.
- It drives pages with `chrome.debugger`, that is Chrome's own protocol: `Input.dispatchMouseEvent`,
  `Input.dispatchKeyEvent`, `Page.captureScreenshot`, `DOM.*`, `Network.*`, `Page.*`. WebKit does not speak it, so
  each of those has to be rebuilt in `engine/webkit.c`.
- Its service worker is a module and some content scripts load modules, which the extension layer refuses so far.
- Anthropic's help pages say that only Chrome is supported, and that it needs a paid plan. Signing in cannot be
  tried without the reader's account.

What works today instead: `platelet --mcp` lets Claude Code list, open and read tabs, and press and fill in things.

Likely work in `engine/ext.c` and `engine/ext.js`:

- Extension pages in the side panel, which today holds only web pages and notes.
- The parts of `chrome.debugger` it uses (screenshots, mouse, keyboard, page text), built on what the
  engine already does for its own window.
- Clear consent: this extension can act as the user on every site, so installing it has to say so,
  and there has to be a visible way to stop it.

## Being built

- More privacy settings
- Containers, workspaces, and closing old tabs by themselves

## Next

- The first real benchmark run on GitHub, in place of the placeholders in the README
- Trying what only real things can show: security keys and phones as passkeys, a film on Netflix, calls with other people,
  a Nextcloud server, public push services
- Updates through GitHub releases, once Platelet is ready for its first one (decided on 2026-12-25)
- Windows with WebView2, only once the Linux version is feature complete; no alpha before that

## Not planned to change soon

- Extensions that stop or change requests, such as uBlock Origin: WebKit gives extensions no way to do that. Ad and tracker
  blocking is built in instead.
- Signing in to Firefox Sync itself: Mozilla gives access only to its own programs. Platelet has its own encrypted sync, and
  takes over the tabs that Firefox Sync left in Firefox.
