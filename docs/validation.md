# Validation

Run `.\build.ps1` to build and test both configurations as a standard user.
With AltTabC closed, run `.\smoke-test.ps1` to check startup, hidden windows
and clean shutdown. Use the [interactive checklist](manual-test.md) for
keyboard and mouse input, foreground changes, UAC prompts and sign-in.

## Installer tests

Use a disposable Windows VM for interactive installation tests. Installation,
uninstallation and startup registration change system state. Start from a
standard shell when checking how elevation prompts appear.

The manual [Installed lifecycle workflow](../.github/workflows/installed-lifecycle.yml)
builds unsigned packages on a fresh GitHub-hosted Windows runner, verifies
checksums and installs the application. It registers the startup task, starts
AltTabC, uninstalls it while running and checks for remaining processes,
files, registry entries and tasks. The [test script](../tests/InstalledLifecycle.ps1)
requires a GitHub-hosted runner. This workflow has read-only repository access.

## Release

The manual [Release workflow](../.github/workflows/release.yml) publishes a
GitHub release from main. It checks the package hashes, installed version and
startup task permissions, then uninstalls before publishing. Run Installed
lifecycle separately to cover uninstallation with the application running.

For local signing, set `ALTTABC_SIGN_PFX` and, if needed,
`ALTTABC_SIGN_PASSWORD` before running `package.ps1`. The release workflow
reads the optional GitHub secrets `WINDOWS_SIGNING_CERTIFICATE_BASE64` and
`WINDOWS_SIGNING_CERTIFICATE_PASSWORD`. Keep certificate files and passwords
out of the repository.
