#!/bin/bash
# Only run the installed binary on the live system volume. Use each user's
# identity to read their settings and update their own LaunchAgent, plus
# install a LoginWindow pre-login LaunchAgent so remote unlock works after reboot.
[[ "${3:-}" == / ]] || exit 0
executable="${2%/}/YunDesk.app/Contents/MacOS/YunDesk"
[[ -x "$executable" ]] || exit 0

# Clean up any legacy root --macos-daemon / root YunDesk instance left over
# from pre-fix LoginWindow sessions so it cannot keep respawning after upgrade.
# Anchor end-of-path so YunDeskUpdater (running as root during OTA) is never killed!
/usr/bin/pkill -9 -u root -f "/YunDesk\.app/Contents/MacOS/YunDesk([[:space:]]|$)" 2>/dev/null || true

primary_home=""
while read -r account uid; do
    [[ "$uid" =~ ^[0-9]+$ && "$uid" -ge 500 && "$account" != nobody ]] || continue
    user_home="$(/usr/bin/dscl . -read "/Users/$account" NFSHomeDirectory 2>/dev/null | awk '{print $2}')"
    if [[ -n "$user_home" && -f "$user_home/.cache/CrossDesk/config.ini" && -z "$primary_home" ]]; then
        primary_home="$user_home"
    fi
    /usr/bin/sudo -n -H -u "#$uid" -- /bin/sh -c '
        if [ -f "$HOME/.cache/CrossDesk/config.ini" ] ||
           [ -f "$HOME/Library/LaunchAgents/CrossDesk.plist" ]; then
            exec "$1" --autostart-migrate
        fi' sh "$executable" ||
        echo "CrossDesk will retry startup migration on the next launch for $account." >&2
done < <(/usr/bin/dscl . -list /Users UniqueID)

if [[ -n "$primary_home" && -d "$primary_home/.cache/CrossDesk" ]]; then
    mkdir -p /var/root/.cache/CrossDesk
    chmod 700 /var/root/.cache/CrossDesk
    cp -Rf "$primary_home/.cache/CrossDesk/." /var/root/.cache/CrossDesk/ 2>/dev/null || true
    cat > /Library/LaunchAgents/cn.iyunci.yundesk.loginwindow.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>cn.iyunci.yundesk.loginwindow</string>
    <key>LimitLoadToSessionType</key>
    <array>
        <string>LoginWindow</string>
    </array>
    <key>ProgramArguments</key>
    <array>
        <string>${executable}</string>
        <string>--autostart</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>KeepAlive</key>
    <true/>
    <key>ThrottleInterval</key>
    <integer>3</integer>
</dict>
</plist>
PLIST
    chown root:wheel /Library/LaunchAgents/cn.iyunci.yundesk.loginwindow.plist
    chmod 644 /Library/LaunchAgents/cn.iyunci.yundesk.loginwindow.plist
fi
exit 0
