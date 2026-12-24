# Releasing

Releases are automated by `.github/workflows/release.yml`.

## Steps

1. Update `CHANGELOG.md` and the `project(... VERSION ...)` in `CMakeLists.txt` and `src/core/config.hpp` (`kVersion`).
2. Ensure CI is green on `main` (`.github/workflows/ci.yml` builds Linux/macOS/Windows, runs sanitizers, verifies deterministic packaging plus the Unix and Windows installers end-to-end).
3. Commit any release fixes, then create and push an annotated version tag pointing at that commit:
   ```bash
   git tag -a v0.1.0 -m "Atomic Glance 0.1.0"
   git push origin v0.1.0
   ```
   Alternatively run the `Release` workflow manually with an existing tag.

## What the release workflow does

- Builds optimized Release binaries on `ubuntu-24.04` (x86_64), `ubuntu-24.04-arm` (arm64), `macos-15` (arm64), and `windows-2022` (MSYS2 UCRT64, x64). Homebrew no longer ships Intel macOS bottles for GTK4, so the prebuilt macOS release is Apple Silicon only; Intel macOS builds from source.
- Uses `SOURCE_DATE_EPOCH` and `-ffile-prefix-map` plus deterministic packaging for reproducible archives.
- Runs `ctest` on every platform.
- Signs where credentials are configured:
  - **Linux:** optional GPG detached `.asc` signatures (`GPG_PRIVATE_KEY`, `GPG_PASSPHRASE`).
  - **macOS:** Developer ID `codesign` (`APPLE_CERTIFICATE_P12`, `APPLE_CERTIFICATE_PASSWORD`, `APPLE_SIGNING_IDENTITY`) with optional notarization (`APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`); ad-hoc `codesign -s -` otherwise.
  - **Windows:** Authenticode `signtool` with SHA-256 timestamping (`WINDOWS_CERTIFICATE_BASE64`, `WINDOWS_CERTIFICATE_PASSWORD`); unsigned otherwise.
- Produces `.tar.gz` (Linux/macOS) and `.zip` (Windows, with bundled DLLs and GTK runtime data), merges every archive into one `SHA256SUMS.txt`, verifies it with `sha256sum -c`, and publishes a versioned GitHub Release with install instructions.

## Required repository secrets (optional but recommended)

| Secret | Purpose |
| --- | --- |
| `GPG_PRIVATE_KEY`, `GPG_PASSPHRASE` | Base64-encoded GPG key + passphrase for `.asc` signatures |
| `APPLE_CERTIFICATE_P12`, `APPLE_CERTIFICATE_PASSWORD`, `APPLE_SIGNING_IDENTITY` | Developer ID code signing |
| `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD` | Apple notarization |
| `WINDOWS_CERTIFICATE_BASE64`, `WINDOWS_CERTIFICATE_PASSWORD` | Authenticode PFX signing |

Without these secrets, CI still builds, packages, checksums, and publishes release binaries (unsigned where signing was not configured). This is stated honestly in the release notes.

## Verifying a published release

```sh
curl -fsSLO https://github.com/<owner>/<repo>/releases/download/v0.1.0/SHA256SUMS.txt
curl -fsSLO https://github.com/<owner>/<repo>/releases/download/v0.1.0/atomic-glance-0.1.0-linux-x86_64.tar.gz
sha256sum -c SHA256SUMS.txt
```
