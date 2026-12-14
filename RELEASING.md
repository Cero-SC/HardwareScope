# Releasing HardwareScope

HardwareScope releases are built by GitHub Actions from the tagged source. The
stable update manifest is changed only after GitHub has published and verified
the release assets.

## What counts as a shipped update

A source push is not a shipped app update. Every user-facing release needs a new,
strictly increasing version, a matching tag, a downloadable installer, and the
verified stable manifest. Never reuse a version for different public binaries.
Do not announce an update as available until **Publish verified update manifest**
and its Windows production-client download check both succeed. If automation
publishes a release without triggering its release event, manually run that
workflow; it can safely retry without rewriting an older or equal manifest.

## Release process

1. Merge changes through Windows CI. Set a higher CMake version and add
   `docs/release-notes/RELEASE_NOTES_<version>.md`. Lead with visible changes,
   update instructions and limitations. Put implementation details last.
2. Push the matching vX.Y.Z tag from main. **Build and publish release** now
   produces a candidate artifact only. It tests the updater from the tagged
   stable feed, then runs the pinned 2.0.12 upgrade, production UI and failure
   recovery jobs automatically on separate Windows runners.
3. Download the successful run's HardwareScope-X.Y.Z-x64 artifact. Qualify
   those exact bytes. Record version, sourceCommit, installerSha256,
   portableSha256, machine, windowsVersion and the tests required by
   [the validator](tests/validate_release_evidence.ps1) in
   `docs/qualification/X.Y.Z.json`. Include links to the runs, FPS fixture,
   reference comparison and at least 300 seconds of resource measurements.
   Redact personal paths and machine identifiers. Merge this reviewed record
   into main. The validator checks the record and hashes, not the truth of
   manually recorded results.
4. Run **Promote qualified HardwareScope release** on main with that run ID.
   Use the optional reference waiver only for an explicitly authorized skip
   documented as skipped. Promotion checks the tagged commit, job results,
   evidence and package hashes before publishing. Never publish by hand or
   reuse a version. Repository administrators can still publish outside Actions.
5. The promotion workflow dispatches **Publish verified update manifest**.
   It checks the public installer against the release record, updates the
   README link and feed together, dispatches Windows CI on that exact commit,
   then fast-forwards main and tests the public download with the Windows client.
   If main advances concurrently, rerun the feed workflow from main.
   Never force-push a feed update.

The recovery scenario verifies rejection before replacement when a prerequisite
fails. It does not simulate arbitrary power loss.

`clean_install_validation.ps1` without `-PreviousInstallerPath` verifies clean
installation and same-version reinstall only. Supply a strictly older native
installer for the historical-upgrade test. These destructive tests are restricted
to disposable hosted Windows runners; never run them on the developer's installed PC.

For a failed release, retain the known-good manifest and prefer a forward repair
version. Do not replace existing public asset bytes or lower the normal stable
version to perform an undocumented rollback.

Never point `updates/latest.json` at a draft, local file, or asset that has not
been downloaded and verified from the public GitHub release.

## Signing gate

The current pipeline publishes unsigned releases until HardwareScope has been
accepted by SignPath Foundation and the repository has been connected to its
SignPath project. Do not add placeholder IDs or tokens to `release.yml`.

The `option(HARDWARESCOPE_REQUIRE_SIGNED_INSTALLER ...)` line in `CMakeLists.txt`
sets the default to `OFF`. Keep it off while installers are unsigned, including
in CI jobs that validate unsigned clean installs and upgrades.
As in v2.0.21, the updater locks the installer and
checks its size and SHA-256 before elevation. Check the CMake cache if reusing
a build directory. With enforcement on, an empty pin blocks all in-app installs.

Once SignPath is live, check that `Get-AuthenticodeSignature` reports `Valid`
on an approved HardwareScope installer and independently confirm the signer
with SignPath. Set `kPinnedPublisherSubject` in `src/installer_signature.cpp`
to the full `(Get-AuthenticodeSignature $installer).SignerCertificate.Subject`
(reverse X.500 order, exact case and spacing). Verify that this subject is
unique to HardwareScope. A shared subject would also admit other projects.

After setting `kPinnedPublisherSubject`, add `-DHARDWARESCOPE_REQUIRE_SIGNED_INSTALLER=ON`
to the `cmake` command in the **Configure x64 Release** step of
`.github/workflows/release.yml` in the same release that first ships SignPath-signed installers. Verify
that the release build accepts the signed installer and rejects an unsigned
copy. Hash the final signed bytes for the manifest.

After acceptance, the release pipeline must submit only GitHub-hosted workflow
artifacts built from the release tag. Signing requests require manual approval.
The HardwareScope application, updater, sensor service, and final installer are
eligible project artifacts. The upstream `PresentMon.exe` binary must remain
outside HardwareScope's signing scope.

After signing is enabled, verify each published executable with
`Get-AuthenticodeSignature` and fail the release if any expected signature is
missing or invalid. Update the signing-status wording in `README.md` only after
that enforcement is active.

If either workflow fails, leave the previous stable manifest unchanged, correct
the source or automation, and rerun the failed workflow.

## Repository-owner rename compatibility

The GitHub owner changed from `Aydren1` to `Cero-SC` after version 2.0.4.
HardwareScope 2.0.4 and earlier accept only installer URLs under the former
owner name. GitHub currently redirects that release path to the current
repository, so `publish-update-manifest.yml` intentionally keeps the legacy
installer URL while verifying and publishing assets from `Cero-SC/HardwareScope`.

New builds fetch the manifest from the current repository and trust release
paths under either owner. Do not remove the legacy URL from the manifest or
validator without an explicit migration plan for installations that have not
yet upgraded past 2.0.4.
