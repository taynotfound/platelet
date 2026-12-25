# Read by both start scripts. With the strict setting, pages find only the fonts that nearly every Linux has:
# the ones a reader added are among the surest marks of a computer. fontconfig can leave out single fonts but not
# all others, so a folder with links to the few is made for it. Which there are is settled as an engine starts.
if grep -qs '^guard 2$' "${XDG_CONFIG_HOME:-$HOME/.config}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/settings"; then
    PLATELET_FONTS=${XDG_CACHE_HOME:-$HOME/.cache}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/fonts
    rm -rf "$PLATELET_FONTS"
    mkdir -p "$PLATELET_FONTS"
    find /usr/share/fonts /run/host/fonts \( -name 'DejaVu*' -o -name 'Liberation*' -o -name 'NotoSans-*' -o -name 'NotoSerif-*' -o -name 'NotoSansMono-*' -o -name 'NotoSansCJK*' -o -name 'NotoColorEmoji*' \) -type f \
        -exec ln -s -t "$PLATELET_FONTS" {} + 2>/dev/null
    # Without any of them, pages would have no letters at all.
    if [ -n "$(find "$PLATELET_FONTS" -type l | head -n 1)" ]; then
        cat > "$PLATELET_FONTS/fonts.conf" <<END
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>$PLATELET_FONTS</dir>
  <include ignore_missing="yes">/etc/fonts/conf.d</include>
  <cachedir prefix="xdg">fontconfig</cachedir>
</fontconfig>
END
        export PLATELET_FONTS FONTCONFIG_FILE="$PLATELET_FONTS/fonts.conf"
    fi
fi
