# Exact-candidate release gates

`Model-free required` always requires the Windows and both macOS production
builds, their clean installed jobs, the Linux musl build and clean installed
job, and the exact release matrix. PRs and manual model-free runs also require
Windows legacy, Linux preview, standard Ubuntu production, macOS diagnostics
and the synthetic installation and release fixtures. No skipped, cancelled
or failed required job passes. Repository
protection must separately require this status; no repository settings are
changed here. No `pull_request_target` runs branch code.

`qualify-installed.yml` downloads a specifically named artifact from the same
workflow run/attempt, queries its GitHub artifact ID/digest, and binds source,
platform and archive SHA before executing the shared clean-installed checker.
It uses the same checkout source as the producer. Historical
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
installed input IDs/digests and archive SHA bind producer to consumer. The matrix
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

No current workflow has a publication job or `contents: write` permission.
The main release workflow builds the four packages and their evidence and
explicitly holds public release. Build success or workflow dispatch grants no
release authorization. A future separately authorized publishing invocation
requires these files beside the immutable matrix:

| File | Required decision and binding |
| --- | --- |
| `terminal-review.json` | `kind: terminal-review`, accepted/approved decision, named reviewer, original completion time, exact source and matrix SHA256, digest-bound review evidence. |
| `human-qualification.json` | `kind: post-review-human-qualification`, named human and later completion time, same source/matrix, checklist complete and recorded advisory exposure decision; exactly four target archive identities and versioned process records. |
| `release-authorization.json` | `kind: separate-public-release-authorization`, explicit later decision by the authorized human, same source/matrix and digest-bound authorization evidence. |

All three use `approved: true`, nonempty `author`, `completedAt`,
`sourceRevision`, `matrixSHA256`, and an `evidence: {path, sha256}` reference
inside the bundle. Human qualification also has `checklistComplete: true`,
`unresolvedAdvisoryAccepted: true`, and
`targets: [{platform, archiveSHA256, records: [{path, sha256}, ...]}]`.
Use the four exact platform/architecture spellings from the compatibility guide.
Each target needs both pinned tiers, both SRT/TXT formats and the cold, warm,
offline, stop-resume, batch, multilingual and short-tail cases in the versioned
process schema. Records must postdate terminal review, precede the human
decision, match package/application/companion hashes, OS/architecture and model
pins, and meet the frozen quality/timing/memory criteria. Those coverage keys
are minimum records; the human still completes every clip and measurement in
the versioned procedure and retains failures. Schema success is not a claim
that the human performed the work or that its referenced measurements are true.

`PublishWindowsRelease.ps1` retains its compatibility filename but validates
all four desktop archives/eight assets. Its default mode validates local
evidence and prints a dry-run plan, making no GitHub call or mutation:

```powershell
./tools/native/PublishWindowsRelease.ps1 -Repository dyne/local-ai-transcribe `
  -Version vX.Y.Z -Revision <exact-reviewed-SHA> `
  -ArtifactDirectory <bundle>/assets -EvidenceDirectory <bundle>
```

Missing approvals fail; there are no real approval examples preapproved in
the source tree. `-AllowSyntheticDryRun` accepts only explicitly synthetic
fixtures for testing and cannot be combined with `-Publish`. A positive dry-run
always returns `publicReleaseAllowed: false`.

Only a separate, explicitly authorized `-Publish` invocation could proceed.
It rejects synthetic evidence and requires an exact main push/manual event,
then rechecks the recorded GitHub run/attempt is completed successfully for
that source before any external write. There is deliberately no configured
workflow that supplies write credentials or invokes this mode now. The human
must separately arrange an authorized delivery step after review/qualification;
this document does not grant an assistant permission to publish or create it.

For new drafts the publisher keeps the version as the title and asks GitHub
to [generate release notes](https://docs.github.com/en/repositories/releasing-projects-on-github/automatically-generated-release-notes)
from merged pull requests. The dry run shows the request without contacting
GitHub. Resuming a draft preserves its notes, including any manual edits.

The retained publisher never overwrites a tag or asset. It requires an exact
lightweight tag, creates/resumes only a matching draft, uploads missing matching
assets, validates every expected asset and the tag, then permits draft-to-public
transition. Conflicts or unexpected assets fail. An existing public release is
verified read-only. A later source or rehashed archive needs new evidence and
approvals, with a new semantic version when public identities differ. Rollback
selects the retained previous Windows installation; immutable releases are not
rewritten. See [the rollout guide](compatibility-guide.md).

Run `tests/native/ReleaseEligibility.ps1 -Work <fresh directory>` to exercise
synthetic successful dry runs and denial for failed checks, historical source/run
receipts, missing targets/captures, modified archives, missing/misbound approvals,
ordering violations and immutable tag/asset conflicts. No real model, inference,
network, tag or release is used. Retain the fixture result beside current CI,
full local GUI-preview CTest evidence and the final reviewed diff.
