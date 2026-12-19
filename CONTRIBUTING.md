# Contributing to SimpleGo Aura

Thank you for your interest. Please read the [Code of Conduct](CODE_OF_CONDUCT.md) first.

## Before you start

- Open an issue to discuss larger changes before you write code.
- Security problems go through [SECURITY.md](SECURITY.md), never through a public issue.
- Read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) so you know which part runs where.

## Types of contributions

Bug reports, documentation fixes, tests, and focused code changes are welcome.

## Development setup

| Tool | Version |
|---|---|
| ESP-IDF | 6.1.1 |
| ESP-Hosted MCU | 3.1.0 (bundled) |
| Python | 3.13 |
| Host build | MinGW-w64 GCC, CMake, Ninja |

See [docs/INTEGRATION.md](docs/INTEGRATION.md) and `build.ps1`. Set `IDF_PATH` and `IDF_TOOLS_PATH` for your machine (see the integration guide); nothing machine-specific belongs in Git. Do not transmit on any radio band without the authorisation your country requires.

## Coding rules

- Keep changes small and focused. No unrelated reformatting.
- No secrets, device identities, local pairing files, private captures, firmware binaries or memory dumps in Git. Only sanitized evidence and synthetic fixtures.
- New source files carry an `SPDX-License-Identifier: AGPL-3.0-only` line.
- Third-party code must have a licence compatible with AGPL-3.0 and be listed in [docs/LEGAL.md](docs/LEGAL.md).

## Commit style

[Conventional Commits](https://www.conventionalcommits.org): `feat:`, `fix:`, `docs:`, `chore:`, `test:`, `refactor:`.

## Pull requests

1. Fork and branch from `main`.
2. Describe what changed and how you checked it.
3. Link the issue, if any.
4. Keep the pull request to one topic.

By contributing you agree that your contribution is licensed under AGPL-3.0.
