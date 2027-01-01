<a id="top"></a>
# Contributing to Catch3

**Contents**<br>
[Where to start](#where-to-start)<br>
[Building and testing](#building-and-testing)<br>
[Two parts, two sets of rules](#two-parts-two-sets-of-rules)<br>
[License of contributions](#license-of-contributions)<br>
[C++ style](#c-style)<br>
[Tests](#tests)<br>
[Documentation](#documentation)<br>
[Code of Conduct](#code-of-conduct)<br>

Canonique maintains Catch3. Issues and pull requests are welcome on
[Canonique/catch3](https://github.com/Canonique/catch3); pull requests go
to the `devel` branch. Report security problems privately, as described in
[SECURITY.md](../SECURITY.md), not in a public issue.


## Where to start

Open an issue before a large change, so that the direction can be agreed
first. A pull request should do one thing, say why in its description and
come with the tests that show it works.


## Building and testing

Bazel is the main build. With [Bazelisk](https://github.com/bazelbuild/bazelisk):

```
bazelisk test //tests/...
```

On Windows, point Bazel at Git's bash first:
`BAZEL_SH="C:\Program Files\Git\usr\bin\bash.exe"`.

CMake builds every test, including the extra tests that check compile-time
configurations. Their scripts need Python 3 with
[defusedxml](https://pypi.org/project/defusedxml/) (`python3-defusedxml` on
Debian, Ubuntu and Fedora, or `requirements-tests.txt`):

```
cmake --preset basic-tests -GNinja -DCATCH3_BUILD_EXTRA_TESTS=ON -DCATCH3_BUILD_EXAMPLES=ON
cmake --build build
ctest --test-dir build -j
```

A Meson build exists as well and is checked in CI. The Xmake and Premake builds
are deprecated: they are not tested, and new APIs are not added to them, so a
change does not need to touch `xmake.lua` or `premake5.lua`.

Before you push, run the repository checks:

```
bazelisk run //tools:check
```

It checks licenses, convenience headers, header guards, file names, that every
place states the same version, and that the single-file distribution is up to
date. A change to anything under `src/` regenerates that distribution:

```
bazelisk run //tools:amalgamate
```

The tools in `tools/` are C++17 and run through Bazel, with arguments after
`--`:

| Tool | Does |
| --- | --- |
| `//tools:amalgamate` | writes the single-file distribution; `-- --check` only compares it |
| `//tools:check` | runs the repository checks |
| `//tools:third_party` | `-- --check` compares `third_party/` with the archives `MODULE.bazel` pins, `-- --update` writes it |
| `//tools:version` | prints the version; `-- <version>` (`MAJOR.MINOR.PATCH`) or `-- --next` (the next patch release) moves every place that states it, and the distribution |
| `//tools:release_notes` | prints a section of the release notes, of `-- <version>` or the current one |
| `//tools:repo_info` | reports the checkout and the tools on `PATH`; `-- --json` writes it as JSON |
| `//tools:rewrite_check` | measures how much of the files in `tools/rewrittenFiles.txt` is still the code of Catch2 3.16.1, whatever its formatting and names, and fails above a limit |


## Two parts, two sets of rules

`src/Progmasoft/Catch3` holds the engine derived from Catch2 3.16.1 alongside
rewritten Catch3 files. Catch3 keeps the test macros and the `Catch::` names in
practice, but does not guarantee compatibility with Catch2;
[the release notes](release-notes.md#top) list every difference. Files
inherited from Catch2 stay under the Boost Software License 1.0, keep the
`Catch2 Authors` header and follow the surrounding Catch2 style; rewritten and
new Catch3 files are under `LGPL-3.0-or-later`. Code that includes Catch3's
headers needs C++17 or later.

Catch3-authored files under `src/Canonique` and `src/Progmasoft` (all files
outside the inherited BSL-1.0 files in `tools/upstreamFiles.txt`) hold the
runner, the results model, property testing, snapshots, approvals, mutation
testing, guided test generation, and test environment helpers. They are
licensed `LGPL-3.0-or-later`, use C++17, report recoverable errors with
`Expected` rather than exceptions, and are formatted with the `.clang-format`
beside them.

`//tools:check` checks that every source file carries the header of its part.


## License of contributions

By contributing, you confirm that you have the right to submit your
contribution, and you agree that it is licensed under the license of the
part it belongs to: the Boost Software License 1.0 for the files inherited
from Catch2 (listed in `tools/upstreamFiles.txt`), and `LGPL-3.0-or-later`
for all other files.


## C++ style

Catch3-authored C++ code under `src/Canonique/`, `src/Progmasoft/`,
`tests/Canonique/`, and `tests/Progmasoft/` follows the
[Canonique CoreCXX Coding Standards](https://github.com/Canonique/coding-standards)
for C++17. `clang-format` and `clang-tidy` enforce what they can; review covers
the rest. Deviations of this project are listed below.

### Deviations

- Files inherited from Catch2 3.16.1 (listed in `tools/upstreamFiles.txt`) keep
  their upstream Boost Software License 1.0 headers and surrounding Catch2
  style until rewritten cleanly from documented behavior and tests.
- Assertion failures in the test-writing API are reported by throwing when
  exceptions are enabled, as required by the Catch2-compatible macro API;
  exceptions stay inside the test execution boundary while runner and tool code
  report recoverable errors with `Expected` or status structs.


## Tests

`tests/SelfTest` tests the test-writing API; `tests/ExtraTests` tests
compile-time configurations and the runner's behaviour around them;
`tests/Canonique` and `tests/Progmasoft` test Catch3's own code, and the
runner's integration tests there start a fixture binary whose tests misbehave
on purpose. A bug fix comes with a test that fails without it.


## Documentation

User documentation lives in `docs/`. A new page is linked from
[the documentation index](Readme.md#top), and a page with sections gets a table
of contents.
A user-visible change gets a line in [the release notes](release-notes.md#top).


## Code of Conduct

Everyone who takes part follows the [Code of Conduct](../CODE_OF_CONDUCT.md).

---

[Home](Readme.md#top)
