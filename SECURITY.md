# Security Policy

## Supported Versions

Only the latest published stable release of HardwareScope receives security updates.

## Reporting a Vulnerability

Please do **not** open a public GitHub issue for security vulnerabilities.

Instead, report vulnerabilities privately through GitHub's [Security Advisories](https://github.com/Cero-SC/HardwareScope/security/advisories/new) for this repository.

When reporting, please include:

- The HardwareScope version and Windows build
- Steps to reproduce or a minimal proof of concept
- Affected component (desktop app, sensor service, updater, installer, or third-party integration)
- Potential impact

## Scope & Related Policies

- **In scope:** HardwareScope application, Windows sensor service, updater manifest/checksum verification, installer behavior, and IPC boundaries.
- **Third-party components:** Issues strictly inside upstream dependencies (such as PawnIO or PresentMon) may also be coordinated with their respective upstream maintainers.
- See [CODE_SIGNING_POLICY.md](CODE_SIGNING_POLICY.md) for signing and release controls, and [PRIVACY.md](PRIVACY.md) for data handling details.
