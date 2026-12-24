#!/bin/sh
# Atomic Glance installer for Linux and macOS.
# Usage: curl -fsSL https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.sh | sh
# Environment: AG_REPO, AG_VERSION, AG_INSTALL_DIR, AG_RELEASE_BASE_URL, AG_UNINSTALL=1

set -eu

fail() {
    printf 'atomic-glance: error: %s\n' "$1" >&2
    exit 1
}

info() { printf 'atomic-glance: %s\n' "$1"; }


AG_REPO=${AG_REPO:-beast-ofcourse/atomic-glance}
AG_VERSION=${AG_VERSION:-}
AG_INSTALL_DIR=${AG_INSTALL_DIR:-"$HOME/.local/bin"}
AG_RELEASE_BASE_URL=${AG_RELEASE_BASE_URL:-}
UNINSTALL=0
for arg in "$@"; do
    case "$arg" in
        --uninstall|-u) UNINSTALL=1 ;;
        --help|-h)
            cat <<'EOF'
Atomic Glance installer
  sh install.sh [--uninstall]
  AG_REPO=owner/repo AG_VERSION=0.1.0 AG_INSTALL_DIR=/path/to/bin sh install.sh
  AG_UNINSTALL=1 sh install.sh
EOF
            exit 0
            ;;
        *) fail "unknown argument: $arg" ;;
    esac
done
[ "${AG_UNINSTALL:-0}" = "1" ] && UNINSTALL=1

download() {
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --retry 3 --connect-timeout 15 -o "$2" "$1" || fail "download failed: $1"
    elif command -v wget >/dev/null 2>&1; then
        wget -q --tries=3 --timeout=15 -O "$2" "$1" || fail "download failed: $1"
    else
        fail "curl or wget is required"
    fi
}

manifest_path() { printf '%s/../share/atomic-glance/installed-files.txt' "$AG_INSTALL_DIR"; }

do_uninstall() {
    manifest=$(manifest_path)
    if [ ! -f "$manifest" ]; then
        manifest="$AG_INSTALL_DIR/atomic-glance-installed-files.txt"
    fi
    if [ ! -f "$manifest" ]; then
        fail "no installation manifest found at $manifest; nothing to uninstall"
    fi
    while IFS= read -r item; do
        [ -n "$item" ] || continue
        rm -f "$item" || fail "could not remove $item"
        dir=$(dirname "$item")
        rmdir "$dir" 2>/dev/null || true
    done < "$manifest"
    rm -f "$manifest"
    rmdir "$(dirname "$manifest")" 2>/dev/null || true
    info "uninstalled Atomic Glance from $AG_INSTALL_DIR"
}

detect_platform() {
    os=$(uname -s)
    case "$os" in
        Linux) PLATFORM=linux ;;
        Darwin) PLATFORM=macos ;;
        *) fail "unsupported operating system: $os (use install.ps1 on Windows)" ;;
    esac
    arch=$(uname -m)
    case "$arch" in
        x86_64|amd64) ARCH=x86_64 ;;
        arm64|aarch64) ARCH=arm64 ;;
        *) fail "unsupported CPU architecture: $arch" ;;
    esac
    if [ "$PLATFORM" = "macos" ] && [ "$ARCH" = "x86_64" ]; then
        fail "prebuilt macOS binaries are Apple Silicon (arm64) only; build from source on Intel macOS (see docs/DEVELOPMENT.md)"
    fi
}

checksum() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        fail "sha256sum or shasum is required to verify downloads"
    fi
}

resolve_version() {
    if [ -n "$AG_VERSION" ]; then
        return
    fi
    if [ -n "$AG_RELEASE_BASE_URL" ]; then
        fail "AG_VERSION is required when AG_RELEASE_BASE_URL is set"
    fi
    info "resolving latest release for $AG_REPO"
    tmp=$(mktemp)
    download "https://api.github.com/repos/$AG_REPO/releases/latest" "$tmp"
    tag=$(sed -n 's/.*"tag_name":[[:space:]]*"v\{0,1\}\([^"]*\)".*/\1/p' "$tmp" | head -n 1)
    rm -f "$tmp"
    [ -n "$tag" ] || fail "could not determine latest release version"
    AG_VERSION=$tag
}

[ "$UNINSTALL" = "1" ] && do_uninstall && exit 0

detect_platform
resolve_version
ASSET="atomic-glance-${AG_VERSION}-${PLATFORM}-${ARCH}.tar.gz"
BASE_URL=${AG_RELEASE_BASE_URL:-"https://github.com/${AG_REPO}/releases/download/v${AG_VERSION}"}

TMPDIR=$(mktemp -d)
trap 'rm -rf "$TMPDIR"' EXIT INT TERM

info "downloading $ASSET"
download "$BASE_URL/$ASSET" "$TMPDIR/$ASSET"
download "$BASE_URL/SHA256SUMS.txt" "$TMPDIR/SHA256SUMS.txt"

expected=$(awk -v name="$ASSET" '$2 == name {print $1; exit}' "$TMPDIR/SHA256SUMS.txt")
[ -n "$expected" ] || fail "no checksum entry for $ASSET in SHA256SUMS.txt"
actual=$(checksum "$TMPDIR/$ASSET")
[ "$actual" = "$expected" ] || fail "checksum mismatch for $ASSET (expected $expected, got $actual)"
info "checksum verified"

mkdir -p "$TMPDIR/extract"
tar -xzf "$TMPDIR/$ASSET" -C "$TMPDIR/extract" || fail "failed to extract $ASSET"
STAGE=$(find "$TMPDIR/extract" -mindepth 1 -maxdepth 1 -type d | head -n 1)
[ -n "$STAGE" ] && [ -d "$STAGE/bin" ] || fail "archive is missing bin/"

if ! "$STAGE/bin/atomic-glance-cli" version >/dev/null 2>&1; then
    missing=""
    if command -v ldd >/dev/null 2>&1; then
        missing=$(ldd "$STAGE/bin/atomic-glance-cli" 2>/dev/null | awk '/not found/ {print $1}' | tr '\n' ' ' | sed 's/ $//')
    fi
    if [ -n "$missing" ]; then
        fail "release binary requires missing shared libraries: $missing (install the runtime prerequisites in docs/INSTALLATION.md)"
    fi
    fail "release binary failed its startup check on this system"
fi

mkdir -p "$AG_INSTALL_DIR"
DATA_DIR="${AG_INSTALL_DIR%/}/../share/atomic-glance"
mkdir -p "$DATA_DIR"

installed=$DATA_DIR/installed-files.txt
: > "$installed"
for binary in "$STAGE"/bin/*; do
    [ -f "$binary" ] || continue
    target="$AG_INSTALL_DIR/$(basename "$binary")"
    cp "$binary" "$target" || fail "could not install $target"
    chmod 755 "$target"
    printf '%s\n' "$target" >> "$installed"
done

if [ -d "$STAGE/share/atomic-glance/extensions" ]; then
    ext_target="$DATA_DIR/extensions"
    mkdir -p "$ext_target"
    cp -R "$STAGE/share/atomic-glance/extensions/." "$ext_target/" || fail "could not install extensions"
    (cd "$ext_target" && find . -type f | sed 's|^\./||' | while IFS= read -r rel; do
        printf '%s\n' "$ext_target/$rel"
    done) >> "$installed"
fi

if [ -f "$STAGE/UNINSTALL.sh" ]; then
    cp "$STAGE/UNINSTALL.sh" "$AG_INSTALL_DIR/UNINSTALL.sh"
    chmod 755 "$AG_INSTALL_DIR/UNINSTALL.sh"
    printf '%s\n' "$AG_INSTALL_DIR/UNINSTALL.sh" >> "$installed"
fi

"$AG_INSTALL_DIR/atomic-glance-cli" version >/dev/null 2>&1 || fail "installed CLI failed its version check"

info "installed Atomic Glance $AG_VERSION to $AG_INSTALL_DIR"
case ":$PATH:" in
    *":$AG_INSTALL_DIR:"*) ;;
    *) info "add $AG_INSTALL_DIR to your PATH to run 'atomic-glance' from anywhere" ;;
esac
info "uninstall with: AG_INSTALL_DIR='$AG_INSTALL_DIR' sh install.sh --uninstall"
