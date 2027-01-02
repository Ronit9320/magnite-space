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

## Local backend and credentials

Magnite binds to 127.0.0.1 and checks the loopback Host header. Use SSH to
run commands on the host. Never expose the listener through a proxy, LAN or
port forward. The API can read local paths and change application data.
The desktop supplies a fresh bearer credential via `MAGNITE_API_TOKEN`.
The foreground service (`--serve`) generates its own. Both authenticate
every request, including `/health`. Legacy manual launches without a token
allow local callers and should use disposable data only.

Treat the **entire** `MAGNITE_HOME/run/backend.json` record as a secret.
It contains the current bearer, separate from Hub credentials and server API
keys. Other processes under your account can read it and exercise API access.
Use a dedicated account and a private local home. Avoid shared or network
storage. Discovery rejects known network mounts because local permissions and
locking cannot be guaranteed. On POSIX the run directory requires 0700 and
files require 0600. Windows uses an explicit user-only DACL. Unsafe paths
prevent publication. The desktop can continue without terminal access if it
can still acquire the lock. This does not make shared storage safe for
private data. The foreground service requires publication. Never copy `run/` into backups, exports, support bundles,
settings, logs, crash reports or source control. Redact the whole record.

A normal exit removes the owner's record. After a crash it may remain until
the next successful launch rotates the credential and replaces it. If startup
reports unsafe permissions, verify independently that the desktop and service
are stopped before inspecting permissions or removing a stale record. Never
kill a process based on the recorded PID. If the file was exposed, stop the
owner, correct the permissions and restart to rotate the credential.

Application data is not encrypted
by Magnite. Treat model files, adapters, datasets, and documents as untrusted inputs.

Publication gates are tracked in [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md).
