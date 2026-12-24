# Security Policy

## Supported versions

| Version | Supported |
| --- | --- |
| 0.1.x | Yes |

## Reporting a vulnerability

Please report security issues privately through GitHub's **Security → Report a vulnerability** flow (or by contacting the maintainers privately). Include:

- Affected version, OS, and architecture
- A minimal PDF or reproduction steps
- Impact assessment (crash, OOB access, decryption bypass, sandbox escape, etc.)

Do not disclose exploit details publicly until a fix and release are available. We aim to acknowledge reports within 7 days and provide a fix or mitigation timeline within 30 days.

## Security model

- PDF content is untrusted. The engine bounds stream decompression (512 MiB), image/JPEG dimensions (65,536 per side), recursion depth (page tree, forms, patterns, functions, destinations), and Lua extension resources (allocator, instruction hook, curated API).
- Release archives ship `SHA256SUMS.txt`; always verify downloads with the installer or `sha256sum -c SHA256SUMS.txt` before running binaries.
- Never commit signing keys, notarization credentials, or API tokens to the repository. Release signing is performed in CI from protected secrets.
