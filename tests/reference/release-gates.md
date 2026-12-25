# Exact-candidate release gates

Pull requests check Windows, Intel macOS and static Linux packages in
clean installations. They also run the legacy Windows, Linux preview and
Ubuntu production tests, macOS diagnostics and synthetic release fixtures.
Manual runs add macOS Arm64 and assemble the four-platform release matrix.
Versioned builds run the four shipping targets and assemble the same matrix.

The **Model-free required** check fails if a required job fails, skips or
gets cancelled. Branch protection must require that check separately.
No workflow runs branch code through `pull_request_target`.

`qualify-installed.yml` downloads a specifically named artifact from the same
workflow run/attempt, queries its GitHub artifact ID/digest, and binds source,
platform and archive SHA before executing the shared clean-installed checker.
It uses the same checkout as the producer and checks that the installed
`NOTICE.txt` matches the source file byte for byte. Historical
`installed-artifacts.yml` is dispatch-only and qualifies the frozen L6 packages;
its green status cannot qualify another source or release.

`CreateReleaseMatrix.ps1` produces `release-evidence-<SHA>-<attempt>` containing
the four unchanged archive/sidecar pairs under `assets/`, source package metadata,
full production CTest/JUnit and inventory identities, native GUI capture files,
installed/runtime receipts, and their paths/digests in `matrix.json`. It verifies
the exact applicable CTest identities and all four 1120/460-wide, 1x/2x native
capture directories. Every target must match the source, run and attempt;
the recorded raw inventory SHA is retained. Only the trusted source's LF bytes
or their exact Windows CRLF encoding are accepted; a different inventory fails,
and the full JUnit identity/count/failure/skip checks remain required.
Installed input IDs/digests and archive SHA bind producer to consumer. The matrix
does not convert a PR merge artifact into an artifact of a later main/review SHA.
Rebuild/requalify that exact SHA when necessary. Do not edit/stamp/repack archives
after qualification: any byte change invalidates all later approvals.

The main release workflow resolves a version over full reachable tag history
using the pinned semantic version action. The historical v2.2.0 native cutover
still requires v3.0.0 with a real BREAKING CHANGE footer; later ranges require
their conventional bump. No-bump ranges stop after version resolution.
Release candidates and exact tag retries run only the four shipping targets.
Each target must provide fresh production CTest, GUI and clean install evidence.
The intended version is configured before the GUI/CLI/companion package build
and retained in all four package metadata records (and macOS bundle version).
PR development matrices have an empty assigned release version and cannot pass
the semantic-version publication gate. Windows naming stays
`local-ai-transcribe-windows-x64.zip`.

## Automatic publication

For a release on `main`, the final job of `build-and-release.yaml` runs only
after version resolution and all required qualification jobs succeed. Only
this job gets `contents: write`. PRs and standalone model-free checks cannot
publish. No job acquires or runs real models. Quality, performance and device
claims require [separate human measurements](production-qualification-v1.md).

The job downloads the exact evidence bundle identified by the qualification
job. It checks the source, version, run ID, producing attempt, artifact IDs,
digests and package receipts before creating the lightweight tag. It creates a
draft with the version as title and asks GitHub to
[generate release notes](https://docs.github.com/en/repositories/releasing-projects-on-github/automatically-generated-release-notes).
It generates a single `SHA256SUMS` from the four verified archive digests.
It uploads the four archives and that manifest, then checks the tag, names,
upload states and digests before making the release public. The per-archive
checksum files are kept in the CI evidence bundle.

If only publication failed, rerun the publishing job to reuse the successful
qualification attempt. A matching draft keeps its existing notes and assets.
If a build or clean installation failed, rerun from version resolution so the
entire package matrix belongs to one attempt. Conflicting tags or assets fail
closed. Existing public releases are verified read-only. Never replace a
published release with different bytes. See the [rollback guide](compatibility-guide.md).

## Local verification

The publisher retains its historical Windows filename. It checks the full
desktop matrix and prints a dry run without contacting GitHub by default.

```powershell
./tools/native/PublishWindowsRelease.ps1 -Repository dyne/local-ai-transcribe `
  -Version vX.Y.Z -Revision <exact-source-SHA> `
  -ArtifactDirectory <bundle>/assets -EvidenceDirectory <bundle>
```

`-AllowSyntheticDryRun` is for fixtures only and cannot be combined with
`-Publish`. Run `tests/native/ReleaseEligibility.ps1 -Work <fresh directory>`
to test artifact integrity, run identity, generated notes, draft recovery,
immutable assets and the separate optional human review records.
