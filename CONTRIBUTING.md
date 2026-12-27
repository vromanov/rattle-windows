# Contributing

Thank you for looking. A contribution is under the [Apache License 2.0](LICENSE), the license of the repository, as
its section 5 says. There is no other agreement to sign. Everyone who takes part follows the
[code of conduct](CODE_OF_CONDUCT.md).

For a bug or an idea, open an issue. For a change larger than a fix, open the issue first, so that we agree on what
it has to do. A change that the upstream port needs as much as this fork belongs upstream first.

## Build and check

Build both programs as [the README](README.md#get-started) says, and run
[its tests](README.md#build-from-source-and-test).

## Rules

- A change to a file of upstream stays small, so that news from upstream merge. New files of the Windows build go to
  `rattle/bootstrap/image/windows`.
- A file of upstream that you change says so at its top: the license asks for that.
- Say "proved" only after `coil build`, and name the promise.
- Code for Windows goes behind `cfg(windows)` where the language allows it. A `.rt` file takes no `cfg` but `test`.
- No test reads or writes a drive as a whole. A test makes its own small folder.
- No path of your computer goes into a file.

## The flow

- `main` always builds.
- Work on a short branch named `area/what`, such as `antt/pack-names`.
- The first line of a commit is `area: what it does`, in the imperative, at most 72 characters. The body says why.
- A pull request with passing checks is merged by squash, and the branch is deleted. Outside contributors work in a
  fork.

GitHub gives a free account no branch rules for a private repository, so while this repository is private the flow is
kept by hand. Once it is public, the maintainer turns the rules on with one command:

```
gh api repos/{owner}/{repo}/rulesets --method POST --input .github/ruleset.json
```

## A pull request needs

- both builds, twice with the same bytes if it changes what goes into them,
- the tests that its change touches,
- a line in [CHANGELOG.md](CHANGELOG.md) under `Unreleased`, if a user notices the change.

## Versions and releases

Versions follow [Semantic Versioning](https://semver.org/), from `0.1.0`. A release holds `rattle.exe`, `antt.dll`,
the map and the SHA-256 of each. A pull request sets the version and moves the lines of `Unreleased` under it in the
changelog. After the merge, the maintainer tags `main` with `vX.Y.Z`.
