# AIShot Upstream Baseline

This directory is based on the Flameshot upstream repository:

- Repository: https://github.com/flameshot-org/flameshot
- Commit: `49dfb928c0141f256a0f512cfbe2b6d20ec264b5`
- Commit date: 2026-10-25
- Commit subject: `fix outdated links in readme (#4998)`
- Initial checkout: 2026-10-26

## Baseline notes

- The source is kept in `flameshot-full` until the AIShot product fork is
  renamed and its package identity is changed deliberately.
- The upstream CMake option `DISABLE_UPDATE_CHECKER` is forced on in this
  baseline. AIShot must not perform application update checks or version
  requests. The manual update policy remains user initiated.
- The upstream Windows packaging workflow uses Visual Studio 2022, Qt 6.9.3,
  CMake, vcpkg, OpenSSL, QHotKey, Qt Color Widgets, and WiX/ZIP packaging.

## Verification status

The commit and source tree were fetched successfully. The Windows x64 Release
baseline was configured and built successfully on Windows 10 with:

- Visual Studio Build Tools 2022 17.14.42 / MSVC 19.44.35229.0
- Windows SDK 10.0.26100.0
- CMake 3.31 (Visual Studio bundled)
- Qt 6.9.3 `msvc2022_64`

The resulting `flameshot.exe` reports version `15.0.0 (49dfb92)` and Qt
`6.9.3`. The default resident process stayed alive for five seconds and had
no TCP connections, which verifies the disabled update-checker path for this
build. GUI capture, tray interaction, multi-monitor DPI, and installer
validation remain desktop acceptance tests.
