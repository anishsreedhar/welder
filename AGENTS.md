# Welder development preferences

- Keep this project at Welder **0.3.2 / PFX Build 004** for all requested changes.
- Version scheme: the version is the upstream Welder release this fork has fully integrated (0.3.2 now); the PFX build number counts every studio build and never resets, also when the version changes. Release tags are `pfx/<version>/build-<NNN>`.
- Do not increase the application version, package version, or build number unless the user explicitly requests it.
- Keep all shared source changes in this repository. The existing launcher is `Welder.bat` and its local application package is `dist\Welder`.
- For application changes, rebuild and verify the Windows editor and refresh that local package so the launcher runs the updated software. Detect machine resources at runtime; do not commit personal absolute paths or local build tools.
