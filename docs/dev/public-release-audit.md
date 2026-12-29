# Public-release audit (before switching the repository to public)

Date: 2026-12-29. Scope: every ref in the repository (`git log --all`: 38 local branches, `origin/main` and 14 tags; 202 commits at scan time, 2918 unique blobs, 45.7 MB). Branch `ci/setup`, based on `main` at `823aaf4`.

## Result

**Status (2026-12-29): the blocker is resolved by owner decision, [D51](../decisions.md#round-9-2026-12-29-public-release-and-ci-m12).** The owner chose option (c) of §3: the full history is pushed as is, including `third_party/gslib/sgsim/sgsim2.f`/`.inc`, with no history rewrite. The licence stayed proprietary at that point, and the repository was made public. **Update (2026-12-29, [D52](../decisions.md#round-10-2026-12-29-licence)):** the Workbench is now GPL-3.0-or-later, including the Gridding Studio copy relicensed by its owner; the root `LICENSE` is the GPL-3.0 text and the component notices are in `NOTICE`.


| Area | Result |
|---|---|
| Secrets (tokens, passwords, keys, `.env`, credentials) | **None found.** |
| Private hosts / IPs / NAS paths | **None found** in file contents or commit messages. |
| Personal e-mail addresses | **None** apart from the configured commit author. All commits use the same author and committer. |
| Large files | **None.** The largest blob is 0.49 MB. |
| Licences | **Resolved by owner decision (D51, 2026-12-29)**: the Statios `sgsim2.f`/`sgsim2.inc` stay, history is not rewritten, `LICENSE` stayed proprietary at the time; since D52 the licence is GPL-3.0-or-later. See below. |
| Vendor files (Surfer, Golden Software, SDKs) | **None.** Only text test outputs and format code written from the published file specifications. |
| Local absolute paths | Fixed in the user and developer docs. The rest are historical records and internal harness scripts, listed below. |

No real secret is in the history, so no history rewrite is needed for secrets.

## 1. Secret scan

- **gitleaks 8.30.1**, `gitleaks git --log-opts=--all` (167 non-merge commits, 19 MB of patches): 5 findings, all false positives.
  - `libs/imported/gs_crs/src/warp_poly.cpp`: the keyword comparisons `key == "polynomialdeg1"` and similar.
  - `tests/imported/gridding/unit/test_t-030.cpp`: `secret = "pw-T030-os-keychain"`, a test value for the OS-keychain round-trip test.
- **A custom scan of every unique blob** in the history (`git rev-list --objects --all` and `git cat-file --batch`), with these patterns:
  - private IPv4 ranges (`10.*`, `172.16–31.*`, `192.168.*`) and `193.6.*`: **0 hits**;
  - UNC paths, `net use`, the NAS share name: **0 hits**;
  - private-key headers, GitHub/AWS/Slack/OpenAI token formats: **0 hits**;
  - `password|api_key|secret|token =` assignments: only code identifiers (`token = trim(token)` and similar) and the T-030 test value;
  - file names such as `.env`, `*.pem`, `*.pfx`, `*.key`, `id_rsa`, `credentials`: **none** in any commit.
- **Commit messages**: no hosts, IPs, NAS paths or credentials. The only e-mail addresses are the author's and `noreply@anthropic.com`, in `Co-Authored-By` trailers.
- **E-mail addresses in content**: only upstream authors inside licence and attribution texts (`LICENSES/`, Qt attributions, ICU) and `support@lessstrict.com` in `libs/imported/gs_core/LICENSE`.
- **Owner handle `Nagyhoho1234`**: appears in `.github/CODEOWNERS` and in the `PROVENANCE.json` / `NOTICE` URLs. That is expected for a public repository.

## 2. Large files

Top 20 blobs over all history: every one is a version of `PROVENANCE.json` (0.24–0.49 MB). The largest files at HEAD are `PROVENANCE.json` (256 KB), `docs/validation/three_way.json` (206 KB) and `libs/imported/gs_io/src/gdal_grids.cpp` (162 KB). No binaries, archives or build outputs were ever committed: no `.exe`, `.dll`, `.lib`, `.pdb`, `.zip` or `.tlb` in any commit. Git LFS is not needed.

## 3. Licences and third-party content

| Content | Licence | Public repository? |
|---|---|---|
| Workbench code | At audit time: `LICENSE` proprietary, final text "still to be issued". **Now (D52): GPL-3.0-or-later**, root `LICENSE` is the GPL-3.0 text. | Allowed: the code becomes visible but stays proprietary. Making the repository public does not grant any licence. **Recommendation:** issue the final `LICENSE` text before or together with the switch, and state plainly that the source is visible but all rights are reserved. |
| `libs/imported/gs_core` and the other Gridding Studio code (`gs_*`) | At audit time: LessStrict Proprietary Software License (§2(a) forbids redistribution). The upstream repository `gridding-software` is **private**. **Now (D52):** the owner, who holds the rights, relicensed this copy to GPL-3.0-or-later (`libs/imported/gs_core/LICENSE`); upstream stays separately licensed. | **Owner to confirm** that the owner holds the rights to LessStrict and agrees to publish this source. Publishing the Workbench publishes the Gridding Studio code it imports. |
| WinGslib, VarioWin (`wg_*`, `vw_*`) | MIT, © the owner | Allowed. The upstream `*-heritage` repositories are already public. |
| GSLIB (`third_party/gslib`) | Stanford GSLIB notice: copy, modify and redistribute while the notice stays intact | Allowed. `NOTICE` and the per-file headers are intact. |
| **Statios `third_party/gslib/sgsim/sgsim2.f`, `sgsim2.inc`** | © 2003 Statios: "this code is for one developer only. Each developer or user of this source code must purchase a separate copy from Statios." | **Decided (D51): option (c), kept as is.** Publishing these source files breaks that condition. They are never built or packaged (`STATIOS-REFERENCE.md`; excluded in `cmake/gw_install.cmake`). The same files are already public in the owner's `gslib-reborn` repository, so going public creates no new exposure, but the licence problem exists in both places. Options: (a) delete the two files at HEAD and replace them with a pointer to `gslib-reborn`. This does not remove them from history, and history becomes public too. (b) Also purge them from history with `git filter-repo --path third_party/gslib/sgsim/sgsim2.f --path third_party/gslib/sgsim/sgsim2.inc --invert-paths` before the switch. That rewrites every commit and tag hash, so it is for the owner to decide; this audit did not do it. (c) Accept the risk, given the existing publication in `gslib-reborn`. Recommendation: (b), and the same clean-up in `gslib-reborn`. |
| Qt 6.8.3 (LGPL-3.0; Qt Charts GPL-3.0) | `LICENSES/Qt/`, attributions for Windows and Linux | Allowed. The GPL parts (Qt Charts, CGAL) were accepted earlier; `THIRD-PARTY-NOTICES` names them. |
| CGAL (GPL-3.0-or-later parts) | `LICENSES/GPL-3.0-*` | Allowed. Same note as Qt Charts. |
| Other libraries (GDAL, PROJ, GEOS, HDF5, ICU, FreeType, ...) | their own texts in `LICENSES/` | Allowed. |

**Surfer and Golden Software.** No Surfer binaries, type libraries, COM headers (`#import`, `.tlh`, `.tli`, `.tlb`, `.olb`) or Golden Software SDK files are in any commit. The material that refers to Surfer is all permitted:

- `tests/parity/surfer/data*/*.json`: numeric grids written by Surfer 30 runs on public test data. These are test outputs.
- `tests/imported/gridding/gs_io/data/surfer_*.bln|.dxf`: small text fixtures.
- The GRD/BLN/GSI readers and writers (`gs_io`, `vw_io`): written from the published format descriptions. "Golden Software" appears only in comments that name the format.
- `docs/open-decisions.md` and `docs/plan.md`: mention `Surfer.exe` as an external tool of the local validation harness.

The harness itself (`surfer-compare`) is not in the repository.

## 4. Local absolute paths

**Fixed on this branch** (user- and developer-facing text):

- `docs/dev/testing.md`, `docs/user/cli.md`, `docs/user/gslib-toolbox.md`: example GSLIB paths changed to `C:/path/to/gslib/bin` or `C:/GSLIB/bin`; the `C:\gw\build\m11` reference removed.
- `third_party/gslib/README.md`: build directory changed to the relative `build\gslib`.
- `docs/validation/README.md`: the Surfer harness is described as a separate, unpublished harness instead of `C:\gridding\surfer-compare`.
- `docs/review/integration-ui-project.md`: removed a scratchpad path that contained the local user name.
- `tools/package_smoke.ps1`: the default `-BuildDir` is now `%GW_BUILD_ROOT%\msvc-local`, or else `build\msvc-local`, instead of `C:\gw\build\wsp\msvc-local`. `tools/run_noerrbox.ps1`: example path made relative.
- `tools/validation/README.md`: a note added that the commands use the maintainer's local layout.

**Left as they are, on purpose:**

- `docs/dev/windows.md`: `C:\gw\...` and `C:\Qt\...` appear only in the "Example" column and in the matching example commands.
- Historical review and run records: `docs/review/neon-review-raw.md` (82 links to the review worktree), `docs/review/neon-verdicts.md`, `docs/review/integration-*.md`, `docs/plan.md`, `docs/open-decisions*.md`, `docs/validation/report.md`. They record where things were run, and rewriting them would falsify the record. A reader sees local paths, not secrets.
- Test fixtures and harness specs that need the paths, as stored provenance or harness inputs: `tests/parity/surfer/data*/*.json` (`"source": "... C:/gridding/surfer-compare ..."`), `tools/validation/surfer_cases/*.json`, `tools/import_specs/*.json` (import source roots), and `tests/imported/gridding/unit/test_t-041.cpp` (a path string used as test data).
- Internal Surfer-harness scripts (`tools/validation/*.py`, `HARNESS = r"C:\gridding\surfer-compare"`). They only work beside a licensed Surfer and the private harness. The README note covers them.
- `tests/unit/gw_model/variogram/CMakeLists.txt`: an `EXISTS` fallback to a local vmodel build. It is ignored when the path does not exist, so it does nothing on other machines.

The local user name `admin` remains in the history of `docs/review/integration-ui-project.md` (a Windows scratchpad path). This is harmless.

## 5. Before switching to public

1. ~~Decide the Statios `sgsim2.*` question (§3).~~ Done: D51, kept as is, no history rewrite.
2. ~~Confirm the LessStrict and `gs_core` publication rights, and issue the final `LICENSE` text.~~ Done: D51, the owner published the source; D52 then issued the final licence, GPL-3.0-or-later, for the Workbench and the Gridding Studio copy.
3. Set the repository options listed in [ci.md](ci.md#security-public-repository): approval for outside contributors, read-only default workflow token, package visibility after the first `main` run.
