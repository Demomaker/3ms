# Security Policy

## Reporting a vulnerability

Please do not report security vulnerabilities in a public GitHub issue.

Report them through one of these private channels:

- GitHub private vulnerability reporting:
  <https://github.com/LMMS/lmms/security/advisories/new>
- Email: `lmms-devel@lists.sourceforge.net` (subject prefix: `[security]`)

Please include as much of the following as you can:

- LMMS version or commit (see Help → About), operating system, and architecture
- A minimized project or import file (`.mmp`, `.mmpz`, MIDI, SoundFont, sample, …)
  that triggers the issue, if applicable
- Steps to reproduce, and the observed impact
- A stack trace, crash log, or sanitizer report (ASan/UBSan builds are run
  nightly in CI, see `.github/workflows/sanitizers.yml`)

You should receive an acknowledgement within 7 days. Fixes are coordinated
with the reporter before public disclosure; reporters are credited unless they
prefer to remain anonymous.

## Supported versions

| Version                                   | Supported |
| ----------------------------------------- | --------- |
| `1.3.0-alpha` and development builds      | Yes       |
| Latest stable release                     | Yes       |
| Older releases                            | No — please upgrade |

Security fixes land on the development branch first and appear in the next
release or pre-release build.

## Scope

In scope:

- Opening untrusted project files (`.mmp`/`.mmpz`), templates, and presets
- Importing untrusted files: MIDI, SoundFont2/GIG, samples and other audio
- Headless rendering (`--render`) of untrusted projects
- Native plugin hosting (VST, LV2, LADSPA) — a crash or memory-safety issue
  reachable without a deliberately malicious plugin binary
- Installers, update mechanisms, and privileged helper processes

Out of scope:

- Malicious plugin binaries or samples the user deliberately installed or
  loaded — plugins are native code and run with the user's privileges by design
- Issues that require local code execution, write access to the installation,
  or running as root (LMMS refuses to run as root by default)
