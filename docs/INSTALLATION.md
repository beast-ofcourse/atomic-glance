# Installation

## One-line install (recommended)

### Windows (PowerShell)

```powershell
irm https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.ps1 | iex
```

### Linux / macOS (POSIX sh)

```sh
curl -fsSL https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.sh | sh
```

Both installers:
- Detect OS and CPU architecture (`x86_64`/`arm64` on Unix, `x64`/`arm64` on Windows).
- Resolve the latest GitHub Release (or use `AG_VERSION`), download the matching archive and `SHA256SUMS.txt`, and **verify the SHA-256 checksum before extracting**.
- Install `atomic-glance`, `atomic-glance-cli`, and bundled Lua extensions into an isolated directory, verify the CLI with `--version`, and write an installed-files manifest.
- Register the desktop launcher entry: on Linux, write `dev.atomicglance.AtomicGlance.desktop` to `${XDG_DATA_HOME:-$HOME/.local/share}/applications` plus the application icon under `icons/hicolor/scalable/apps/atomic-glance.svg`; on Windows, create an **Atomic Glance** Start Menu shortcut. Uninstall removes the launcher entry, icon, and shortcut.
- Fail gracefully on unsupported platforms, missing download tools, network errors, and checksum mismatches, cleaning up temporary files.

### Environment overrides

| Variable | Default | Purpose |
| --- | --- | --- |
| `AG_REPO` | `beast-ofcourse/atomic-glance` | GitHub `owner/repo` for release downloads |
| `AG_VERSION` | latest release | Version number without leading `v` |
| `AG_INSTALL_DIR` | `$HOME/.local/bin` (Unix), `%LOCALAPPDATA%\Programs\AtomicGlance` (Windows) | Binary install directory |
| `AG_RELEASE_BASE_URL` | GitHub release URL | Override base URL (mirrors or local testing) |
| `AG_UNINSTALL` | `0` | Set to `1` to uninstall |

If your repository lives under a different GitHub owner, set `AG_REPO` before running the one-line command:

```sh
AG_REPO=myorg/atomic-glance curl -fsSL https://raw.githubusercontent.com/myorg/atomic-glance/main/installers/install.sh | sh
```

```powershell
$env:AG_REPO='myorg/atomic-glance'; irm https://raw.githubusercontent.com/myorg/atomic-glance/main/installers/install.ps1 | iex
```

## Runtime prerequisites for prebuilt binaries

The prebuilt installers are lightweight; they do not bundle the desktop stack on Linux or macOS:

- **Linux (Debian/Ubuntu):** `libgtk-4-1 libfreetype6 liblcms2-2 libssl3 zlib1g` — Lua is linked statically into the release binaries, and `libgtk-4-1` is only required for the GUI.
- **Linux (Fedora):** `gtk4 freetype lcms2 openssl-libs zlib` — Lua is linked statically into the release binaries.
- **macOS (Homebrew, Apple Silicon):** `brew install gtk4 lua freetype lcms2 openssl@3 zlib` (GTK4 also installs its own runtime dependencies). Prebuilt macOS releases are `arm64` only; Intel macOS must build from source ([`DEVELOPMENT.md`](DEVELOPMENT.md)).
- **Windows:** the `.zip` bundles all required DLLs and GTK schema/icon data; no extra packages are needed on Windows 10/11.

The Unix installer runs a startup check on the staged binary before copying anything and reports missing shared libraries (via `ldd`) with an actionable error. If a dependency is missing, install it and re-run the one-line command.

## Manual installation and verification

1. Download the archive for your OS/architecture and `SHA256SUMS.txt` from the [latest release](https://github.com/beast-ofcourse/atomic-glance/releases/latest).
2. Verify:
   ```sh
   sha256sum -c SHA256SUMS.txt
   ```
   On Windows:
   ```powershell
   (Get-FileHash -Algorithm SHA256 .\atomic-glance-0.1.0-windows-x64.zip).Hash
   ```
   Compare with the entry in `SHA256SUMS.txt`. Optional `.asc` GPG signatures can be verified with `gpg --verify atomic-glance-0.1.0-linux-x86_64.tar.gz.asc`.
3. Extract, place `bin/` on your `PATH`, and keep `share/atomic-glance/extensions` next to the binaries.

## Uninstall

Unix:
```sh
curl -fsSL https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.sh | sh -s -- --uninstall
# or: AG_UNINSTALL=1 sh installers/install.sh
# or: "$AG_INSTALL_DIR/UNINSTALL.sh"
```

Windows (PowerShell):
```powershell
$env:AG_UNINSTALL='1'; irm https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.ps1 | iex
# or: & "$env:LOCALAPPDATA\Programs\AtomicGlance\UNINSTALL.ps1"
```

The uninstaller removes every file listed in the installed manifest (including the Linux desktop entry/icon and the Windows Start Menu shortcut), removes the User `PATH` entry on Windows, and cleans up empty directories.

## Build from source

See [`DEVELOPMENT.md`](DEVELOPMENT.md).
