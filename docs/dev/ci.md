# Continuous integration (GitHub Actions)

Two workflows:

- `.github/workflows/ci.yml` runs on pushes to `main`, on pull requests and by hand. It builds and tests on three platforms and packages the result.
- `.github/workflows/cache-keep-warm.yml` runs on Monday and Thursday. It reads the caches so that they do not expire.

The repository is public, and the hosted runners (including macOS) are free for public repositories.

## Jobs

| Job | Runner | Toolchain | Preset | GSLIB |
|---|---|---|---|---|
| `gslib-windows-ifx` | `windows-2025` | MSVC + Intel ifx 2025.3 | (standalone project) | builds `gslib-out`, passed on as an artifact |
| `windows-msvc` | `windows-2025` | MSVC (newest VS on the image), vcpkg, Qt 6.8.3 `msvc2022_64` | `msvc-release` | prebuilt (`GW_GSLIB_BIN_DIR`) |
| `linux-gcc` | `ubuntu-24.04` | GCC 13, gfortran 13, apt libraries, Qt 6.8.3 `gcc_64` | `linux-gcc` | in-tree ExternalProject |
| `macos-clang` | `macos-15` (arm64) | Apple clang (newest Xcode on the image), Homebrew gfortran and libraries, Qt 6.8.3 `macos` | `macos-clang` | in-tree ExternalProject |
| `provenance` | `ubuntu-24.04` | Python | — | — |

Each platform job runs these steps: configure and build (`.github/scripts/ci_build.py`), then the full `ctest` suite, then `cpack` (ZIP on Windows, TGZ elsewhere), then the package smoke test (`tools/package_smoke.ps1` or `tools/package_smoke.sh`). Then it uploads the package as an artifact (kept 14 days). When a step fails, the job uploads `Testing/Temporary`, the CMake configure log, the CPack logs and, on Windows, the vcpkg build logs (kept 7 days).

Notes:

- **Visual Studio version.** The local reference build uses VS 2026. `windows-2025` currently ships VS 2022 (MSVC 14.4x). `ilammy/msvc-dev-cmd` picks the newest VS on the image, so the job moves to VS 2026 when GitHub adds it. Qt's `msvc2022_64` binaries work with both, because they share the v14 ABI. The D50 guard against incremental linking only applies to 14.5x linkers.
- **`msvc-release` and `msvc-local`.** CI uses `msvc-release`. That preset installs the vcpkg manifest into `GW_VCPKG_INSTALLED`, and the binaries come from the NuGet cache. `msvc-local` turns the manifest install off and expects a vcpkg tree that already exists, as on a developer machine, so a fresh runner cannot use it.
- **Linux libraries.** These come from Ubuntu's apt packages, as in [linux.md](linux.md), not from vcpkg. Ubuntu's Qt 6.4 is too old, so Qt comes from aqtinstall. `ci_build.py --reconfigure` runs the configure step a second time after the first build, so the live GSLIB tests register once the in-tree GSLIB bin directory exists. The job generates a `de_DE.UTF-8` locale without root (`LOCPATH`), so the N-18 comma-decimal tests run instead of skipping. The RelWithDebInfo build does not fit in the image's free disk space ("No space left on device" while linking in the first run), so the job first deletes preinstalled toolchains it never uses (Android SDK, .NET, GHC, Swift, CodeQL).
- **Windows tests** run through `tools/run_noerrbox.ps1`. If a DLL is missing, the test then ends with `0xC0000135` instead of opening a modal dialog that would hang the job.
- **Timing budgets.** `GS_TIMING_BUDGET_SCALE=4` relaxes the performance budgets of T-011 and T-019 on the shared 3–4 vCPU runners (`tests/imported/gridding/timing_budget.hpp`).
- **macOS** follows [macos.md](macos.md). The `macos-clang` preset takes Qt from `GW_QT_DIR` and the libraries and gfortran from `/opt/homebrew`, and `tools/package_smoke.sh` checks the `.app` layout. The job runs on `macos-15` and selects the newest non-beta Xcode on the image through `DEVELOPER_DIR` (step "Select the newest Xcode", no `sudo`). Until D53 it needed `macos-26`: Xcode 16's libc++ has no floating-point `std::from_chars` ("call to deleted function from_chars"), and Xcode 26's makes it available only from macOS 26 ("introduced in macOS 26.0"), which pinned the deployment target and the runner. GitHub rarely had `macos-26` capacity (the job was cancelled four times with "The job was not acquired by Runner of type hosted even after multiple attempts"). Since D53 every floating-point parse goes through fast_float (`third_party/fast_float`), the binaries target macOS 15.0, the runner's release (`CMAKE_OSX_DEPLOYMENT_TARGET` in `CMakeLists.txt`), and `macos-15` builds them. On a newer host (the macOS 26 port host) Apple's linker warns that each Homebrew library "was built for newer macOS version" than 15.0: Homebrew builds its bottles for the host's macOS, and at run time the user's own Homebrew supplies libraries for their macOS, so the warnings are expected. SDKs without the AGL framework are handled by `cmake/gw_dependencies.cmake`. The job runs only on demand (D54): `gh workflow run ci.yml -f macos=true`, because GitHub's arm64 macOS runners were never available for this repository; pushes and PRs skip it. The Homebrew cache entry is written by the first such run that completes on `main`. The formula list `.github/ci/brew-macos.txt` is the list of macos.md section 1 without `cmake` and `python@3.11`, which the runner image provides.
- **Not in CI (yet).** The ASan/UBSan build ([linux.md §7](linux.md#7-sanitizers)) and the full-suite run under `LC_ALL=de_DE.UTF-8`. Both are cheap to add as extra jobs on `ubuntu-24.04` that reuse the same apt and Qt caches.

## Caching: nothing large is downloaded twice

Every hosted runner starts as a fresh VM. The owner requires that the large inputs never come from upstream again after the first run. Two mechanisms make that true.

### 1. vcpkg binaries: NuGet feed on GitHub Packages (permanent)

The Windows job sets `VCPKG_BINARY_SOURCES=clear;nuget,https://nuget.pkg.github.com/<owner>/index.json,<mode>`, and authenticates with the job's `GITHUB_TOKEN`:

- On pushes to `main` the mode is `readwrite` and the job has `packages: write`. vcpkg pushes each port as soon as it is built, so even a failed cold run keeps the ports it finished.
- On pull requests the mode is `read`. A PR from a fork gets a read-only token whatever the workflow asks for, so it can never push.
- `VCPKG_NUGET_REPOSITORY` writes the repository URL into each package. GitHub then links the package to this repository, and it inherits the repository's visibility.

Why NuGet and not `actions/cache`: an actions cache entry is evicted after 7 days without a read, and the whole repository has a 10 GB cache limit. A cold vcpkg build of the GDAL/PROJ/HDF5/CGAL tree takes about 1–2 hours on a 4-vCPU runner. GitHub Packages storage and transfer are free for public packages and never expire, and every package is keyed by vcpkg's ABI hash. A change to `vcpkg.json` or the baseline therefore rebuilds only the ports whose hash changed. Size: about 1.5–2.5 GB for `x64-windows` (release and debug). This does not count against the actions cache.

Linux and macOS do not use vcpkg, because their libraries come from apt and Homebrew. vcpkg's NuGet provider would need mono on those runners. If a later port moves them to vcpkg, add a `files` binary source backed by `actions/cache`, or install mono and reuse the same feed.

### 2. Everything else: `actions/cache` with stable keys, saved only from `main`

Local composite actions in `.github/actions/` restore an entry, install only on a miss, and save only when `save` is true. That is the case for pushes to `main` (`GW_CACHE_SAVE`). Pull requests read the main-branch entries and never write their own, so they cannot use up the 10 GB budget.

| Entry | Action | Key (changes when…) | Size (compressed, estimate) |
|---|---|---|---|
| Qt 6.8.3 `msvc2022_64` + Charts | `qt` | Qt version, arch, modules, aqtinstall version | ~0.6 GB |
| Qt 6.8.3 `gcc_64` + Charts | `qt` | same | ~0.4 GB (measured: 1.6 GB unpacked, 0.40 GB gzip) |
| Qt 6.8.3 `macos` (universal) + Charts | `qt` | same | ~0.8 GB |
| ifx 2025.3, trimmed install dir | `ifx-windows` | ifx version, install/trim scripts, cache number | ~1.0 GB |
| GSLIB programs built with ifx (`gslib-out`) | in `ci.yml` | GSLIB sources, build scripts, ifx version | ~0.02 GB |
| vcpkg tool (ports at the baseline, `vcpkg.exe`, `nuget.exe`) | `vcpkg-tool` | `builtin-baseline` | ~0.1 GB |
| apt `.deb` files (Ubuntu 24.04) | `apt-cached` | package list, image, month | ~0.4 GB |
| Homebrew bottles (macOS 15) | `brew-cached` | formula list, image, month | ~1.2 GB |
| **Total** | | | **~4.5 GB** |

Measured on the first day (`gh cache list`): Qt macOS 1.16 GiB, Qt Windows 327 MiB, Qt Linux 297 MiB, ifx 379 MiB (trimmed), apt 93 MiB, vcpkg tool 17 MiB, GSLIB 5 MiB, 2.25 GiB together before the first Homebrew entry. The vcpkg feed holds 137 packages; a warm Windows job restores them in about 20 s. A hit on the apt entry still downloads the few `.deb` files Ubuntu has updated since the entry was written (2 MB on the second run), because an exact hit is not saved again; the monthly key picks them up.

When a key changes, the old entry stays until it has gone 7 days unread. The apt and Homebrew keys roll over monthly, so for about a week each month both entries exist. The peak is therefore about 6–7 GB, under the 10 GB limit. If the budget gets tight, look at the macOS Qt entry first: it holds universal binaries, and an arm64-only copy would be about half the size.

How the actions avoid upstream downloads:

- **Qt.** Only a cache miss runs aqtinstall, which downloads from download.qt.io.
- **ifx.** The ~2 GB offline installer is downloaded from Intel only on a miss. While `third_party/gslib` is unchanged, the GSLIB job restores `gslib-out` and does not touch ifx at all.
- **apt.** `apt-get update` still reads the package index from the runner's Ubuntu mirror. That is a few MB from the same datacentre, and it cannot be avoided without pinning a stale index. The `.deb` files come from the cache, and only packages updated since the entry was written are downloaded. Each monthly entry starts from the previous month's (`restore-keys`), and `apt-get autoclean` drops superseded `.deb` files.
- **Homebrew.** With `HOMEBREW_NO_AUTO_UPDATE=1` the formula versions are the image's. Bottles already in `~/Library/Caches/Homebrew/downloads` are reused, and bottles of newer formula versions come from ghcr.io once. `brew cleanup --prune=90` stops the entry from growing.
- **vcpkg tool.** On a miss, one shallow fetch of microsoft/vcpkg at the baseline commit, plus the bootstrap.

### 3. Keep-warm

`cache-keep-warm.yml` runs on Monday and Thursday at 04:23 UTC, and can also be started by hand. It restores every entry listed above, using the same composite actions in `restore-only` mode and the same keys, and builds nothing. The gap between two reads is never more than 4 days, so no entry reaches the 7-day eviction. The workflow needs no secrets, and its token is `contents: read`.

GitHub turns off scheduled workflows in a public repository after 60 days without activity. If that happens, turn it back on in the Actions tab.

## Security (public repository)

- **Triggers.** The workflow uses `pull_request`, never `pull_request_target`. Code from a fork PR runs with a read-only `GITHUB_TOKEN` and no repository secrets. The workflow uses no secrets apart from `GITHUB_TOKEN`.
- **Least privilege.** The workflow default is `contents: read`. Only `windows-msvc` asks for `packages: write`, for the NuGet feed, and the feed is written only when `GW_CACHE_SAVE` is true (pushes to `main`).
- **Cache poisoning.** PR runs never save caches. Entries come only from `main` runs or from the keep-warm workflow, which only reads.
- **Pinning.** Every external action is pinned to a full commit SHA, with the version in a comment. Update them deliberately, for example with Dependabot's `github-actions` ecosystem. aqtinstall is pinned with `==` in `.github/actions/qt`.
- **Recommended repository settings.** These are set by hand in the repository settings, not in this branch:
  - Actions → General → "Require approval for all outside collaborators".
  - Workflow permissions "Read repository contents".
  - After the first green run on `main`, check under Packages that the vcpkg packages are linked to this repository and public. If they are not, set "Inherit access from source repository".

### Self-hosted runners: rejected

A self-hosted runner, such as the development workstation with its warm vcpkg, Qt and ifx trees, would avoid downloads completely. On a public repository, though, any fork PR can run arbitrary code on that machine: workflow files are part of the PR. GitHub's own guidance is not to use self-hosted runners with public repositories. They would only be acceptable with all of these restrictions:

- an ephemeral, isolated VM per job;
- a runner group limited to this repository and to workflows triggered by `push` on `main`;
- approval required for every outside contributor.

The caches above make that unnecessary.
