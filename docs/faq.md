<a id="top"></a>

> **Catch3 API reference:** Catch3 began as a fork of Catch2 3.16.1; it keeps
> the test macros (such as `TEST_CASE` and `REQUIRE`) and the `Catch::` names,
> but does not guarantee compatibility with Catch2.
> [The release notes](release-notes.md#top) list every difference. Headers and
> build names are Catch3's own (`<Progmasoft/Catch3/TestMacros.hpp>`,
> `find_package(Catch3)`, `Catch3::Catch3WithMain`); see
> [Catch3 additions](progmasoft-catch3.md) for its own APIs.

# Frequently Asked Questions (FAQ)

**Contents**<br>
[How do I run global setup/teardown only if tests will be run?](#how-do-i-run-global-setupteardown-only-if-tests-will-be-run)<br>
[How do I clean up global state between running different tests?](#how-do-i-clean-up-global-state-between-running-different-tests)<br>
[Why cannot I derive from the built-in reporters?](#why-cannot-i-derive-from-the-built-in-reporters)<br>
[What is Catch3's ABI stability policy?](#what-is-catch3s-abi-stability-policy)<br>
[What is Catch3's API stability policy?](#what-is-catch3s-api-stability-policy)<br>
[Does Catch3 support running tests in parallel?](#does-catch3-support-running-tests-in-parallel)<br>
[Can I compile Catch3 into a dynamic library?](#can-i-compile-catch3-into-a-dynamic-library)<br>
[What repeatability guarantees does Catch3 provide?](#what-repeatability-guarantees-does-catch3-provide)<br>
[My build cannot find `Progmasoft/Catch3/UserConfig.hpp`, how can I fix it?](#my-build-cannot-find-progmasoftcatch3userconfighpp-how-can-i-fix-it)<br>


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


<a id="does-catch2-support-running-tests-in-parallel"></a>

## Does Catch3 support running tests in parallel?

Yes. [The runner](progmasoft-runner.md#top) runs the tests of a program in
parallel worker processes, with time limits and retries. An external test
runner can also split a program's tests:
[see the section on parallel tests](usage-tips.md#parallel-tests).


<a id="can-i-compile-catch2-into-a-dynamic-library"></a>

## Can I compile Catch3 into a dynamic library?

Yes, Catch3 supports the [standard CMake `BUILD_SHARED_LIBS`
option](https://cmake.org/cmake/help/latest/variable/BUILD_SHARED_LIBS.html).
However, the dynamic library support is provided as-is. Catch3 does not
provide API export annotations, and so you can only use it as a dynamic
library on platforms that default to public visibility, or with tooling
support to force export Catch3's API.


<a id="what-repeatability-guarantees-does-catch2-provide"></a>

## What repeatability guarantees does Catch3 provide?

There are two places where it is meaningful to talk about Catch3's
repeatability guarantees without taking into account user-provided
code. First one is in the test case shuffling, and the second one is
the output from random generators.

Test case shuffling is repeatable across different platforms, and
generally across versions as well, but we might break it from time to time.

The random generators use distributions of their own, as Catch2 has since
3.5.0, that should be repeatable across different platforms, with few caveats.
For details see the section on random generators in the [Generator
documentation](generators.md#random-number-generators-details).

**Important: the distributions of the standard `<random>` are not specified
to be repeatable across different platforms.**


## My build cannot find `Progmasoft/Catch3/UserConfig.hpp`, how can I fix it?

`Progmasoft/Catch3/UserConfig.hpp` is a generated header that contains user
compile time configuration. It is generated by CMake/Meson/Bazel during
build. If you are not using either of these, your three options are to

1) Build Catch3 separately using build tool that will generate the header
2) Use the amalgamated files to build Catch3
3) Use CMake to configure a build. This will generate the header and you
   can copy it into your own checkout of Catch3.



---

[Home](Readme.md#top)
