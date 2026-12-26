#!/bin/sh
# Makes Platelet at home on the desktop. Without a word, or with `default`, it becomes the program for web links;
# `undefault` gives them back to the browser that had them, `pin` and `unpin` see to the task bar, and `look` changes
# nothing. At the end it says how things are: "default 0|1" and "pin 0|1", or "pin none" where it knows no way.
here=$(dirname "$(readlink -f "$0")")
# An AppImage is mounted somewhere new on each start, so the entry names the file itself.
program=${APPIMAGE:-$(readlink -f "$here/../platelet")}
data=${XDG_DATA_HOME:-$HOME/.local/share}
before=${XDG_CONFIG_HOME:-$HOME/.config}/platelet/browser-before
kinds="x-scheme-handler/http x-scheme-handler/https text/html"

# Puts Platelet into the desktop's menu.
entry() {
    mkdir -p "$data/applications" "$data/icons/hicolor/scalable/apps" || exit 1
    for icon in "$here/../platelet.svg" "$here/../pack/platelet.svg"; do [ -f "$icon" ] && cp "$icon" "$data/icons/hicolor/scalable/apps/platelet.svg" && break; done
    cat > "$data/applications/platelet.desktop" <<X
[Desktop Entry]
Type=Application
Name=Platelet
Comment=A small Material 3 web browser
Exec="$program" %u
Icon=platelet
Categories=Network;WebBrowser;
MimeType=text/html;x-scheme-handler/http;x-scheme-handler/https;
Terminal=false
X
    update-desktop-database "$data/applications" 2>/dev/null
}

handler() { LC_ALL=C gio mime x-scheme-handler/https 2>/dev/null | sed -n '1s/.*[ :]\([^ ]*\.desktop\).*/\1/p'; }

# `xdg-settings` gives up on a KDE without qtpaths, and puts the old browser back. GLib's own tool
# writes the same file and asks no other program.
links_to() {
    for kind in $kinds; do
        gio mime "$kind" "$1" >/dev/null 2>&1 || { xdg-settings set default-web-browser "$1"; return; }
    done
}

# The task bars of Plasma, through its own scripting. A bar nobody changed has no list of its own yet, so what
# Plasma shows then is written down with it.
plasma() {
    gdbus call --session --timeout 5 --dest org.kde.plasmashell --object-path /PlasmaShell --method org.kde.PlasmaShell.evaluateScript "
var want = '$1', mine = 'applications:platelet.desktop', bars = 0, has = 0;
panels().forEach(function (p) { p.widgets().forEach(function (w) {
    if (w.type != 'org.kde.plasma.icontasks' && w.type != 'org.kde.plasma.taskmanager') return;
    w.currentConfigGroup = ['General'];
    var now = String(w.readConfig('launchers', '?'));
    var list = now == '?' ? (w.type == 'org.kde.plasma.icontasks' ? ['applications:systemsettings.desktop', 'applications:org.kde.discover.desktop', 'preferred://filemanager', 'preferred://browser'] : []) : now.split(',').filter(function (x) { return x; });
    var at = list.indexOf(mine);
    if (want == 'pin' && at < 0) list.push(mine);
    if (want == 'unpin' && at >= 0) list.splice(at, 1);
    if (want == 'pin' && at < 0 || want == 'unpin' && at >= 0) { w.writeConfig('launchers', list.join(',')); w.reloadConfig(); }
    bars++;
    if (list.indexOf(mine) >= 0) has++;
}); });
print(bars ? 'pin ' + (has ? 1 : 0) : 'pin none');" 2>/dev/null | grep -o 'pin [01none]*'
}

gnome() {
    all=$(gsettings get org.gnome.shell favorite-apps 2>/dev/null) || return
    case $all in *"'platelet.desktop'"*) has=1 ;; *) has=0 ;; esac
    if [ "$1" = pin ] && [ $has = 0 ]; then
        case $all in *"[]"*) all="['platelet.desktop']" ;; *) all="${all%]}, 'platelet.desktop']" ;; esac
        gsettings set org.gnome.shell favorite-apps "$all" && has=1
    elif [ "$1" = unpin ] && [ $has = 1 ]; then
        all=$(printf %s "$all" | sed "s/, 'platelet.desktop'//; s/'platelet.desktop', //; s/\['platelet.desktop'\]/[]/")
        gsettings set org.gnome.shell favorite-apps "$all" && has=0
    fi
    echo "pin $has"
}

bar() {
    said=
    case ${XDG_CURRENT_DESKTOP:-} in
        *KDE*) said=$(plasma "$1") ;;
        *GNOME*|*Unity*) said=$(gnome "$1") ;;
    esac
    echo "${said:-pin none}"
}

do=${1:-default}
case $do in
    default)
        entry
        was=$(handler)
        [ -n "$was" ] && [ "$was" != platelet.desktop ] && mkdir -p "$(dirname "$before")" && echo "$was" > "$before"
        links_to platelet.desktop ;;
    undefault)
        was=$(cat "$before" 2>/dev/null)
        [ -n "$was" ] && links_to "$was" ;;
    pin) entry ;;
esac
if [ "$(handler)" = platelet.desktop ]; then ours=1; else ours=0; fi
echo "default $ours"
bar "$do"
[ "$do" != default ] || [ $ours = 1 ]
