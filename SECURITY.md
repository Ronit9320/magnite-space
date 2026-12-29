# Security policy

## Reporting a vulnerability

Report it privately on GitHub: open the repository's
[**Security** tab and choose **Report a vulnerability**](https://github.com/Ronit9320/magnite-space/security/advisories/new).
Only the maintainers can read the report.

If that button is missing, open a public issue that only asks for a private way to
report a security problem. Do not post exploit details, credentials, private datasets,
or personal filesystem contents in public issues.

Include the affected version or commit, operating system, reproduction steps using
synthetic inputs, impact, and any proposed fix. This is a small preview project, so
there is no promised response time.

## Supported versions and scope

Magnite is in pre-release development; no stable release support window is
established yet. Security fixes go into the newest preview, so reports should
identify the exact version and, where possible, check it against the newest one.

The backend is intended for the local desktop and binds to 127.0.0.1. It exposes
local-path and mutation operations. When the desktop app launches it, a per-launch
secret (`MAGNITE_API_TOKEN`, passed in the environment, not on the command line) is
required on every request except `/health`, requests whose `Host` is not loopback are
refused, and on Linux/macOS a second backend cannot open the same data folder. A backend started by
hand without that variable has no credential check (the `Host` check still applies).
Linux integration checks cover authentication, data-folder locking and updater
coordination. Earlier macOS evidence is recorded separately. Windows byte-range locking is implemented; native verification is tracked in
the multi-platform integration plan. The secret is visible to other processes of the same user.
Do not expose it as a public or LAN service. Application data is not encrypted
by Magnite. Treat model files, adapters, datasets, and documents as untrusted inputs.

Publication gates are tracked in [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md).
