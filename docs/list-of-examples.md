<a id="top"></a>

> **Catch3 API reference:** Catch3 began as a fork of Catch2 3.16.1; it keeps
> the test macros (such as `TEST_CASE` and `REQUIRE`) and the `Catch::` names,
> but does not guarantee compatibility with Catch2.
> [The release notes](release-notes.md#top) list every difference. Headers and
> build names are Catch3's own (`<Progmasoft/Catch3/TestMacros.hpp>`,
> `find_package(Catch3)`, `Catch3::Catch3WithMain`); see
> [Catch3 additions](progmasoft-catch3.md) for Progmasoft APIs.

# List of examples

## Already available

- Test Case: [Single-file](../examples/010-TestCase.cpp)
- Test Case: [Multiple-file 1](../examples/020-TestCase-1.cpp), [2](../examples/020-TestCase-2.cpp)
- Assertion: [REQUIRE, CHECK](../examples/030-Asn-Require-Check.cpp)
- Fixture: [Sections](../examples/100-Fix-Section.cpp)
- Fixture: [Class-based fixtures](../examples/110-Fix-ClassFixture.cpp)
- Fixture: [Persistent fixtures](../examples/111-Fix-PersistentFixture.cpp)
- BDD: [SCENARIO, GIVEN, WHEN, THEN](../examples/120-Bdd-ScenarioGivenWhenThen.cpp)
- Listener: [Listeners](../examples/210-Evt-EventListeners.cpp)
- Configuration: [Provide your own output streams](../examples/231-Cfg-OutputStreams.cpp)
- Configuration: [Provide your own main](../examples/232-Cfg-CustomMain.cpp)
- Generators: [Create your own generator](../examples/300-Gen-OwnGenerator.cpp)
- Generators: [Use map to convert types in GENERATE expression](../examples/301-Gen-MapTypeConversion.cpp)
- Generators: [Run test with a table of input values](../examples/302-Gen-Table.cpp)
- Generators: [Use variables in generator expressions](../examples/310-Gen-VariablesInGenerators.cpp)
- Generators: [Use custom variable capture in generator expressions](../examples/311-Gen-CustomCapture.cpp)


The checked-in examples above are the maintained examples. Additional assertions,
reporters, and configuration features are documented in the reference pages;
this catalog does not link to source files that do not exist.

---

[Home](Readme.md#top)
