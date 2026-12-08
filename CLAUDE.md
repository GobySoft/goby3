# CLAUDE.md

Guidance for Claude when working in this repository.

## Code comments

- Default to no comments. Well-named identifiers and clear code should speak for themselves.
- Only add a comment when the *why* isn't obvious from the code.
- When a comment is warranted, keep it short: a single line beats a paragraph.
- Don't explain *what* the code does, restate the diff, or reference the current task/fix/caller (e.g. "used by X", "added for the Y flow"). That belongs in the commit message or PR description, not the code.
- Don't overly emphasis historical reasons for the change, assume the current state of the code speaks for itself.
- The exception to these rules is for unit tests - these can be documented with more verbosity when it helps the developers to understand how the test functions and what it tests.

## Documentation

- Keep documentation concise and writtten in a style similar to the rest of the project.
- When in doubt leave the documentation unwritten, but provide an outline for the human developers to use to fill out the rest of the document.
- Prefer figures to text when an idea can be better explained graphically.

## Release notes

- Add an entry to `release.md` under the upcoming version for each user-visible change, in the existing sections (Middleware, Acomms, Interface tools, Bugs, ...).
- One short bullet per change: what changed, and the option or command that controls it. Leave out implementation detail and rationale; the PR and docs carry those.
- Link the issue or PR, e.g. `([#429](https://github.com/GobySoft/goby3/pull/429))`.

## Versioning and ABI

- The SONAME is `MAJOR.MINOR`, so patch releases must keep the ABI of their series; `scripts/abi_check.sh` checks this. CI runs it only on `3.0` and tags, so run it locally before merging a change to a public header or a compiled Protobuf message. A change that breaks it (including a new field in a compiled Protobuf message) needs the next minor version in `CMakeLists.txt` if the series has already been released.

## Dependencies

- Do not add dependencies to the minimal build: the apt package list of the `amd64-resolute-minimal-build` job in `.circleci/config.yml` is the floor, and everything must compile with only those packages.
- A new third-party library is an optional feature: find it quietly, gate it behind an `enable_*` CMake option that defaults to ON only when it is found, define a `HAS_*` macro, and keep the code compiling and the tools usable without it.
- A transport that forms its own library (`goby_zeromq`, `goby_moos`, `goby_zenoh`) is gated by a `build_*` option instead, as its siblings are, and needs no `HAS_*` macro: code that depends on it lives in that library.

## Branches

- Name a feature branch with a short description of the change followed by the release branch it targets: `add-goby-test-tool/3.0`, `fix-udpm-reassembly/3.1`.

## Pull requests

- When asked to build or implement something, open a pull request against the release branch it targets once the work is committed and pushed, without waiting to be asked.
