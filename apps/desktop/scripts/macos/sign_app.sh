#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <app-bundle>" >&2
    echo "Set CROSSDESK_MACOS_SIGN_IDENTITY to a full Developer ID Application name." >&2
    echo "Without an identity, the bundle receives an ad-hoc signature for local use." >&2
    exit 2
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_BUNDLE="$1"
SIGN_IDENTITY="${CROSSDESK_MACOS_SIGN_IDENTITY:-}"
if [[ -z "$SIGN_IDENTITY" && -n "${YUNDESK_MACOS_LOCAL_IDENTITY:-}" ]]; then
    # Local upgrades must keep the previous app's signing identity.
    SIGN_IDENTITY="$YUNDESK_MACOS_LOCAL_IDENTITY"
    if ! [[ "$SIGN_IDENTITY" =~ ^[A-Fa-f0-9]{40}$ ]]; then
        echo "Expected the SHA-1 identity of the previous Apple Development certificate." >&2
        exit 1
    fi
fi
if [[ -z "$SIGN_IDENTITY" ]]; then
    # Prefer the existing installed app's signing certificate so macOS TCC keeps
    # Screen Recording / Accessibility permissions across upgrades.
    INSTALLED_AUTH=""
    if [[ -d "/Applications/YunDesk.app" ]]; then
        INSTALLED_AUTH="$(codesign -dvv /Applications/YunDesk.app 2>&1 | sed -n 's/^Authority=\(Apple Development: .*\)$/\1/p' | head -n 1 || true)"
    fi
    if [[ -n "$INSTALLED_AUTH" ]] && security find-identity -v -p codesigning 2>/dev/null | grep -Fq "\"$INSTALLED_AUTH\""; then
        DETECTED="$INSTALLED_AUTH"
    else
        DETECTED="$(security find-identity -v -p codesigning 2>/dev/null | sed -n 's/.*"\(Apple Development: [^"]*\)".*/\1/p' | head -n 1 || true)"
    fi
    SIGN_IDENTITY="${DETECTED:--}"
fi
SIGN_ARGS=(--force --sign "$SIGN_IDENTITY")
APP_ARGS=()

case "$SIGN_IDENTITY" in
    -) ;;
    "Apple Development: "*)
        SIGN_ARGS+=(--timestamp=none)
        ;;
    "Developer ID Application: "*)
        SIGN_ARGS+=(--options runtime --timestamp)
        APP_ARGS+=(--entitlements "$SCRIPT_DIR/entitlements.plist")
        ;;
    "${YUNDESK_MACOS_LOCAL_IDENTITY:-}")
        SIGN_ARGS+=(--timestamp=none)
        ;;
    *)
        echo "CROSSDESK_MACOS_SIGN_IDENTITY must be a Developer ID, Apple Development name, or '-'." >&2
        exit 1
        ;;
esac

if [[ -n "${CROSSDESK_MACOS_KEYCHAIN:-}" ]]; then
    SIGN_ARGS+=(--keychain "$CROSSDESK_MACOS_KEYCHAIN")
fi

for executable in YunDesk crossdesk_updater; do
    if [[ ! -x "$APP_BUNDLE/Contents/MacOS/$executable" ]]; then
        echo "Missing app executable: $APP_BUNDLE/Contents/MacOS/$executable" >&2
        exit 1
    fi
done

if [[ ! -d "$APP_BUNDLE/Contents/Frameworks" ]]; then
    echo "Missing bundled frameworks: $APP_BUNDLE/Contents/Frameworks" >&2
    exit 1
fi

# Sign nested code explicitly, from the inside out. The updater also runs
# outside the bundle, and must retain its own valid Developer ID signature.
while IFS= read -r -d '' library; do
    codesign "${SIGN_ARGS[@]}" "$library"
done < <(find "$APP_BUNDLE/Contents/Frameworks" -type f -name '*.dylib' -print0)
codesign "${SIGN_ARGS[@]}" "$APP_BUNDLE/Contents/MacOS/crossdesk_updater"
codesign "${SIGN_ARGS[@]}" ${APP_ARGS[@]+"${APP_ARGS[@]}"} "$APP_BUNDLE"
codesign --verify --deep --strict --verbose=2 "$APP_BUNDLE"

echo "App signed with: $SIGN_IDENTITY"
