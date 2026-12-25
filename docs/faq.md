<a id="top"></a>

> **Catch3 API reference:** Catch3 began as a fork of Catch2 3.16.1; it keeps
> the test macros (such as `TEST_CASE` and `REQUIRE`) and the `Catch::` names,
> but does not guarantee compatibility with Catch2.
> [The release notes](release-notes.md#top) list every difference. Headers and
> build names are Catch3's own (`<Progmasoft/Catch3/TestMacros.hpp>`,
> `find_package(Catch3)`, `Catch3::Catch3WithMain`); see
> [Catch3 additions](progmasoft-catch3.md) for Progmasoft APIs.

# Frequently Asked Questions (FAQ)

**Contents**<br>
[How do I run global setup/teardown only if tests will be run?](#how-do-i-run-global-setupteardown-only-if-tests-will-be-run)<br>
[How do I clean up global state between running different tests?](#how-do-i-clean-up-global-state-between-running-different-tests)<br>
[Why cannot I derive from the built-in reporters?](#why-cannot-i-derive-from-the-built-in-reporters)<br>
[What is Catch3's ABI stability policy?](#what-is-catch3s-abi-stability-policy)<br>
[What is Catch3's API stability policy?](#what-is-catch3s-api-stability-policy)<br>
[Does Catch2 support running tests in parallel?](#does-catch2-support-running-tests-in-parallel)<br>
[Can I compile Catch2 into a dynamic library?](#can-i-compile-catch2-into-a-dynamic-library)<br>
[What repeatability guarantees does Catch2 provide?](#what-repeatability-guarantees-does-catch2-provide)<br>
[My build cannot find `Progmasoft/Catch3/UserConfig.hpp`, how can I fix it?](#my-build-cannot-find-catch2catch_user_confighpp-how-can-i-fix-it)<br>


## How do I run global setup/teardown only if tests will be run?

Write a custom [event listener](event-listeners.md#top) and place the
global setup/teardown code into the `testRun*` events.


## How do I clean up global state between running different tests?

Write a custom [event listener](event-listeners.md#top) and place the
cleanup code into either `testCase*` or `testCasePartial*` events,
depending on how often the cleanup needs to happen.


## Why cannot I derive from the built-in reporters?

They are not made to be overridden, in that we do not attempt to maintain
a consistent internal state if a member function is overridden, and by
forbidding users from using them as a base class, we can refactor them
as needed later.


<a id="what-is-catch2s-abi-stability-policy"></a>
## What is Catch3's ABI stability policy?

Catch3 provides no ABI stability guarantee. Its C++ interfaces should be
compiled with a consistent compiler and build configuration.

Catch3 is not designed to be distributed as a dynamic library, and you
should really be able to compile everything with the same compiler binary.


<a id="what-is-catch2s-api-stability-policy"></a>
## What is Catch3's API stability policy?

Catch3 began as a fork of Catch2 3.16.1; it keeps the test macros and the
`Catch::` names, but does not guarantee compatibility with Catch2. Before
`1.0.0`, Catch3's own APIs may also change between minor releases;
[the release notes](release-notes.md#top) list every difference. Verify the
API against the Catch3 version you build.


## Does Catch2 support running tests in parallel?

Not natively, no. We see running tests in parallel as the job of an
external test runner, that can also run them in separate processes,
support test execution timeouts and so on.

However, Catch2 provides some tools that make the job of external test
runners easier. [See the relevant section in our page on best
practices](usage-tips.md#parallel-tests).


## Can I compile Catch2 into a dynamic library?

Yes, Catch2 supports the [standard CMake `BUILD_SHARED_LIBS`
option](https://cmake.org/cmake/help/latest/variable/BUILD_SHARED_LIBS.html).
However, the dynamic library support is provided as-is. Catch2 does not
provide API export annotations, and so you can only use it as a dynamic
library on platforms that default to public visibility, or with tooling
support to force export Catch2's API.


## What repeatability guarantees does Catch2 provide?

There are two places where it is meaningful to talk about Catch2's
repeatability guarantees without taking into account user-provided
code. First one is in the test case shuffling, and the second one is
the output from random generators.

Test case shuffling is repeatable across different platforms since v2.12.0,
and it is also generally repeatable across versions, but we might break
it from time to time. E.g. we broke repeatability with previous versions
in v2.13.4 so that test cases with similar names are shuffled better.

Since Catch2 3.5.0 the random generators use custom distributions,
that should be repeatable across different platforms, with few caveats.
For details see the section on random generators in the [Generator
documentation](generators.md#random-number-generators-details).

Before this version, random generators relied on distributions from
platform's stdlib. We thus can provide no extra guarantee on top of the
ones given by your platform. **Important: `<random>`'s distributions
are not specified to be repeatable across different platforms.**


## My build cannot find `Progmasoft/Catch3/UserConfig.hpp`, how can I fix it?

`Progmasoft/Catch3/UserConfig.hpp` is a generated header that contains user
compile time configuration. It is generated by CMake/Meson/Bazel during
build. If you are not using either of these, your three options are to

1) Build Catch2 separately using build tool that will generate the header
2) Use the amalgamated files to build Catch2
3) Use CMake to configure a build. This will generate the header and you
   can copy it into your own checkout of Catch2.



---

[Home](Readme.md#top)
