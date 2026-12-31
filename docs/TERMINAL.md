# Magnite Terminal

Use Python 3.10 or later. From the repository root in an activated virtual environment,
choose the installation that fits the host.

```bash
python -m pip install ./terminal                     # client only
python -m pip install ./backend ./terminal           # client and local service
python -m pip install './backend[ml]' ./terminal     # include training dependencies
```

Run `magnite --help` or `magnite version` offline. The version belongs to
`magnite-terminal` and can differ from the desktop and backend release.
Bare `magnite` prints help. The groups `servers`, `connect`, `tools`, `mcp` and
`knowledge` are reserved and return usage errors until implemented.
