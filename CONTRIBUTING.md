# Contributing

Bug reports, test scenes, documentation fixes and code are welcome. Report
security problems privately ([SECURITY.md](SECURITY.md)).

## Bugs

Open a [GitHub issue](https://github.com/joaovbs96/usd-mitsuba/issues) with the
`.xml` file, how you opened it, your platform, OpenUSD version and plugin
commit, and the warnings.

## Changes

Build as in [docs/building.md](docs/building.md) and run the whole suite
([tests](docs/testing.md)):

```
ctest --test-dir build -C Release --output-on-failure
```

- Code that other importers can use belongs in
  [usd-scene-import-core](https://github.com/joaovbs96/usd-scene-import-core).
- Every element that cannot be imported gives a warning or note with its line
  number; messages never quote the file.
- Add a test for each behaviour change. Update and review golden files in the
  same commit; keep the line endings of fixtures and golden files.
- Update the docs with the behaviour; code blocks must match their files in
  `examples/` (tested).
- C++17, the existing layout and names, an SPDX header in each source file.

Small commits with short imperative subjects; one topic per pull request, with
how you tested it. No unrelated formatting changes, local paths or private
notes. Contributions are licensed under the [Apache License 2.0](LICENSE).
