# On the way to a beta

What a person expects of a browser they use all day. A point counts as working only once somebody has done it with
pointer and keys in the built browser, on a KDE desktop with Intel graphics, and looked at the result. Unit tests do
not count here.

## Works

- First start: all seven steps of the setup, with the default browser and the task bar
- Typing an address, back, forward, find in page
- Typing right after a page, a tab or the find field has opened
- Tabs: new, click, close, bring back, right-click menu, groups, containers, private
- Two tabs side by side, and typing in either
- A second window with the same tabs (Ctrl+N)
- Links of other programs in the small window; local files, also with pictures beside them
- Forms: text, copy and paste, check boxes, lists by pointer and keys, choosing a file, signing in
- Dialogs of pages: alert, confirm, pop-up windows, right-click menu, double click
- Downloads, their list, and printing into a file
- Notifications: the question, the notification, and a click on it
- Films: in the page, full screen by the page's button and by the film's own, by their own address, and in the small
  window (Alt+P). In full screen the pointer hides, and Escape leaves
- The same typing, films and hidden pointer in an X11 session
- Bitwarden: the key in login fields, several logins, the window with the rest
- Tabs of the last run come back, also after Platelet was killed
- Scrolling with the wheel and with Space, Page Down, Home and End
- Light and dark theme, and windows down to about 480 points wide
- Settings, bookmarks, history, extensions, about
- Adding an extension from the store
- Moving through a page by keyboard in the Full engine: links with Tab and Enter, find, copy
- Files dragged from another program onto a page and onto a file field
- Another profile, with a window and settings of its own

## Broken

- The Light engine: Tab goes round the buttons of the browser and never to the links of the page
- Speed in heavy web apps. Speedometer 3.1 on the same laptop, same hidden desktop: Chromium 11.7, WebKitGTK by itself
  6.0, Platelet 5.5 to 5.7 with dark pages off and 3.6 with them on. So WebKitGTK is about half as fast as Chromium
  before Platelet does anything, and turning light pages dark costs a third of the rest

## Not tested

- Middle click and Ctrl+click on links, pinned tabs, the reload and home buttons, searching from the address bar
- The packed AppImage of this version: all of this was done with the same files in a folder
- Scrolling with a real touchpad, and swiping back and forward: the test desktop only has a wheel
- Printing on a real printer
- Notifications on a desktop other than KDE's, and with the browser in the background
- Protected video, calls with other people, security keys, phone passkeys, touch screens
- NVIDIA and AMD graphics with this version
- GNOME and other desktops

