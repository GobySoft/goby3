---
name: release
description: Prepare a Goby3 release (or prerelease) up to the point of tagging - check CI and ABI, finish the release.md notes, bump the version in CMakeLists.txt and src/python/goby/_version.py, update the copyright headers, commit "Release X.Y.Z", draft the GitHub release notes and the openocean-build debian/changelog entry. The maintainer signs and pushes the tag. Use when asked to make, cut or prepare a Goby3 release.
argument-hint: "[version, e.g. 3.8.1 or 3.9.0~rc1]"
---

# Goby3 release

Follows https://github.com/GobySoft/goby3/wiki/ReleaseChecklist and the packaging in
https://github.com/openocean-software/openocean-build (`projects/goby3/`).

**Never create, sign or push the release tag, and never publish the GitHub release.** The
maintainer signs the tag with their GPG key (openocean-build only builds tags signed by a key in
`projects/goby3/maintainers.yaml`). Stop at each "Maintainer" step and hand over the exact
commands.

## Versions and tags

| CMakeLists.txt / Debian | `_version.py` | Tag | openocean-build channel |
|---|---|---|---|
| `3.8.0` | `3.8.0` | `3.8.0` | release |
| `3.9.0~rc1` (also `~alphaN`, `~betaN`) | `3.9.0` | `3.9.0_rc1` | beta |

- Tags are bare versions, `~` becomes `_`. Tags are annotated, signed, message `Release X.Y.Z`.
- The prerelease suffix goes in `GOBY_VERSION_PATCH` (`"0~rc1"`). `_version.py` holds the release
  version only; `src/python/tests/test_version.py` compares it with `MAJOR.MINOR.PATCH` up to the
  `~`.
- SOVERSION is `MAJOR.MINOR` (derived in `CMakeLists.txt`; nothing to edit). A patch release must
  keep the ABI of its series; an ABI break needs a new minor version (see `CLAUDE.md`).
- The release branch is the series branch (currently `3.0`, the default branch).

## 1. Pick the version and check the branch

1. `git fetch origin --tags --force` and check out the up-to-date release branch with a clean tree
   and full history (`git fetch --unshallow` if needed: the copyright script uses `git blame`).
2. Last release: `git describe --tags --abbrev=0 --match "3.*"`. Changes since:
   `git log --oneline <last>..HEAD`.
3. Version: use the argument if given. Otherwise propose one and confirm with the user:
   - `GOBY_VERSION_*` in `CMakeLists.txt` already ahead of the last tag (bumped for an ABI break)
     → that version.
   - Otherwise a patch bump, unless the changes call for a minor (new features / ABI change).
4. Open pull requests into the branch:
   `gh api "repos/GobySoft/goby3/pulls?state=open&base=<branch>&per_page=100" --jq '.[] | "#\(.number) \(.title)"'`.
   List them and ask which (if any) must be merged first. Don't merge them yourself.

## 2. Check build, tests and ABI

1. CI on the branch head: `gh api repos/GobySoft/goby3/commits/<sha>/status` (CircleCI) and
   `.../commits/<sha>/check-runs`. Everything must be green; report anything pending or failed.
2. Build and run the unit tests locally if the toolchain is available
   (`GOBY_CMAKE_FLAGS="-Denable_testing=ON" ./build.sh`, then
   `ctest --test-dir build --output-on-failure`); say so if it isn't. A full build is slow, so CI
   being green on the exact head is the gate; the local run is a cross-check.
3. For a patch release: `scripts/abi_check.sh` (needs `abidiff`) must exit 0. For a new minor it
   exits 0 with "No release of the X.Y series yet". CircleCI's `amd64-resolute-abi-check` also runs
   on the tag, and `release-upload` won't run without it.

Stop and report if anything fails.

## 3. Release notes in `release.md`

`release.md` is kept up to date as PRs merge (see `CLAUDE.md`), so this is a check, not a rewrite.

1. Make sure the top section is `## Version X.Y.Z` (rename an "upcoming" heading if there is one;
   add the section if missing).
2. Compare it with the merged PRs since the last tag. List any user-visible change without an
   entry and propose a bullet for each in the existing style: one short bullet, the option or
   command that controls it, the issue/PR link. Leave internal-only changes (CI, tests,
   refactors) out unless users must act on them.
3. A new minor version must have an entry for the SONAME change under Middleware.

Show the user the additions before committing them.

## 4. Bump the version and the copyright headers

1. `CMakeLists.txt`:
   - `GOBY_VERSION_MAJOR` / `_MINOR` / `_PATCH` to the new version (with `~` in `_PATCH` for a
     prerelease).
   - The release-tarball date, `set(GOBY_VERSION_DATE "YYYY.MM.DD")` in the `else()` branch of the
     "Compiling from release tarball" block, to today's date.
2. `src/python/goby/_version.py`: `__version__` to the release version (no prerelease suffix).
3. Copyright headers: `cd scripts && ./update_copyright.sh`. It rewrites the header of every
   `.cpp`/`.h` under `src/` from `git blame`; check that the diff touches only headers (years and
   author lists), and that nothing under `src/util/thirdparty/` changed.
4. Configure once (`cmake -S . -B build`) and check it reports the new version; run
   `python3 src/python/tests/test_version.py` (needs no build).

Commit in two commits, so the version bump stays easy to review:
- `Update copyright headers` (the script's output only).
- `Release X.Y.Z` (`CMakeLists.txt`, `_version.py`, and `release.md` if step 3 changed it; no
  other text in the subject, matching earlier releases).

Where the commits go:
- **Local session, user can push the release branch:** commit on the release branch and don't
  push. The maintainer pushes it with the tag (step 6).
- **Cloud session (can't push the release branch):** commit on `release-X.Y.Z/<branch>`, push it,
  and offer a PR into the release branch titled `Release X.Y.Z`. The maintainer squash-merges it in
  GitHub's web UI; the tag goes on that PR's `merge_commit_sha`
  (`gh api repos/GobySoft/goby3/pulls/<n> --jq .merge_commit_sha`).

## 5. Draft the GitHub release notes

Write `release-notes-X.Y.Z.md` to the scratchpad (not the repo), in the style of earlier releases
(`gh api 'repos/GobySoft/goby3/releases?per_page=3' --jq '.[].body'`): the body of the
`## Version X.Y.Z` section of `release.md`, unchanged (its `###` headings and bullets, without the
`## Version` line). Add at the end:

`**Full Changelog**: https://github.com/GobySoft/goby3/compare/<last>...<tag>`

Show the notes to the user.

## 6. Maintainer: sign and push the tag

Hand over these, filled in with the release commit's **full hash** (never a branch name such as
`origin/3.0`, which may be stale in the maintainer's clone):

```bash
git fetch origin <branch>
git tag -s <tag> -m "Release X.Y.Z" <full hash of the release commit>
git push origin <tag>
```

(For a release commit made locally on the release branch and not yet pushed, also push the branch:
`git push origin <branch> <tag>`.)

Then wait for the user to say the tag is pushed. Verify with
`gh api repos/GobySoft/goby3/git/ref/tags/<tag>` and check it points at the release commit and is a
signed annotated tag (`gh api repos/GobySoft/goby3/git/tags/<tag-object-sha> --jq .verification`).

If it points anywhere else, stop at once: cancel the tag's CircleCI pipeline before
`release-upload` reaches packages.gobysoft.org (which won't take a second upload of the same
version), and have the maintainer delete the tag (`git push origin :refs/tags/<tag>`) and re-sign
it on the right hash.

## 7. GitHub release (draft)

Once the tag exists, offer to create a **draft** release from the notes:

```bash
gh api repos/GobySoft/goby3/releases -f tag_name=<tag> -f name="Release X.Y.Z" \
  -F draft=true -F prerelease=<true for ~alpha/~beta/~rc> -F body=@<notes file>
```

Give the user the draft's `html_url`; they review and publish it.

A cloud session can't create or edit releases or security advisories (the GitHub proxy returns
403). There, send the notes file to the user to paste into "Draft a new release", and list any
advisory edits for them to make.

### Security advisories

For each advisory that this release fully fixes, the maintainer sets **Patched versions** to the
new version (affected range unchanged). Leave an advisory that's only partly fixed unpatched and
add a status note to its description instead.

## 8. openocean-build packaging

In `openocean-software/openocean-build` (default branch `main`), `projects/goby3/debian/`. Merging
a `debian/changelog` change to `main` starts `release.yml`, which fetches the signed tag, builds
every target and waits for approval in the `release` environment. So the PR must merge **after**
the tag is pushed; it can be opened earlier as a draft.

1. Prepend a `debian/changelog` entry (distribution always `trixie`, maintainer as in the previous
   entry, RFC 2822 date):

   ```
   goby3 (X.Y.Z-1) trixie; urgency=medium

     * New upstream release X.Y.Z.
     * <packaging changes, if any>

    -- Toby Schneider <toby@gobysoft.org>  <date -R>
   ```

   Prereleases use the Debian version, e.g. `3.9.0~rc1-1`.
2. New minor version (new SONAME `libgoby.so.MAJOR.MINOR`): the library packages `libgobyM.m`,
   `libgoby-moosM.m` and `libgoby-zenohM.m` in `debian/control` (and the `Depends` of the `-dev`
   and other packages on them) and their `.install` files must carry the new name. Usually already
   done when the default branch moved to the new SONAME; check, and add `Replaces`/`Breaks` for the
   previous packages if files moved between them.
3. New installed files (applications, libraries, Python or Julia modules, docs) since the last
   release must land in a package's `.install` file or `not-installed`; compare the release's
   install tree with them, or rely on the build's `dh_missing` failure and fix what it names.
4. Review `debian/rules`, `debian/patches/` and the previous changelog entries for workarounds of
   upstream bugs that this release fixes, and remove them.
5. Check locally if possible: `ci/project-config goby3 release-tag` gives the expected tag.
6. Push to a branch named `goby3-X.Y.Z` (attach the repository with push access first if needed)
   and open a PR titled `Release goby3 X.Y.Z`, as a draft if the tag isn't pushed yet.

Remind the user that after merging they must approve the waiting `release` environment job in
openocean-build's Actions, and that CircleCI's `release-upload` publishes to packages.gobysoft.org
from the tag.

## Checklist to report at the end

- [ ] Open PRs reviewed
- [ ] CI green, ABI check passed (patch releases)
- [ ] `release.md` complete for X.Y.Z
- [ ] Version and tarball date bumped (`CMakeLists.txt`, `_version.py`), copyright headers updated,
      `Release X.Y.Z` committed
- [ ] Tag signed and pushed (maintainer)
- [ ] GitHub release drafted → published (maintainer)
- [ ] Fixed security advisories marked patched (maintainer)
- [ ] openocean-build changelog PR merged → `release` environment approved (maintainer)
- [ ] CircleCI `release-upload` succeeded
