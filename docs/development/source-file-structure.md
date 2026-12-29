# Source File Structure

This page states what one source file is, what it holds and how its content is ordered. It covers C++, Python, TypeScript, Luau, WGSL and Rust. [System Architecture](system-architecture.md) gives the layers and their order. [Code Conventions](code-conventions.md) gives the rules for names, errors, limits and generated files. This page gives the rules for the level below them, which is the file.

Each rule states a property that a reader can see in the file. Each rule has a reason and the production reference that it follows. No rule states a size, and no check counts lines. A long file is a symptom, and the rules tell which property the file lacks. Where two references disagree, the page states the choice and its reason.

## References

<!-- by hand: The authors chose each reference and the rules that follow it. No source declares this choice. -->
| Reference | Used For |
|---|---|
| LLVM Coding Standards | The comment at the top of a file, the include order, private headers and library layers |
| LLVM Support Library | OS code behind one interface |
| Google C++ Style Guide | The header and source pair, self-contained headers, declaration order, file names and class comments |
| C++ Core Guidelines | The rules for source files (SF), interfaces (I), classes (C), resources (R) and concurrency (CP) |
| Chromium | OS file suffixes, `checkdeps`, dialog models and test files beside sources |
| Abseil | The word `internal` for private parts, and thread annotations |
| Large-Scale C++, Volume I, and the BDE libraries | The component: a header and its source file, with a test driver for each component |
| Clang Thread Safety Analysis | Statements of a lock that the compiler checks |
| The Luau source tree | One source file for each script library |
| Dawn | One folder for each graphics backend |
| The Rust Programming Language and the rust-analyzer style guide | Module files, the order of items and unit tests |
| PEP 8, PEP 257, the `httpx` package, pytest and Import Linter | Python modules |
| Google TypeScript Style Guide, the Angular style guide and the source organization of Visual Studio Code | TypeScript modules |
| Roblox Lua Style Guide | The order of a Luau file |
| The shader library of Bevy, and WESL | WGSL files |
| The Single Responsibility Principle and the Common Closure Principle | The findings that start a split |
| On the Criteria To Be Used in Decomposing Systems into Modules | One design decision for each module |
| A Philosophy of Software Design | The findings that keep a file whole |

## Unit of a File

Property 9 of [System Architecture](system-architecture.md#architecture-properties) requires a cohesive area in each file. This page makes the property concrete: a file holds one component. A component is one of these things:

- **A type with its operations.** A class or a struct, with the free functions that work on it.
- **An interface of a subsystem.** The abstract type or the set of functions that other modules call.
- **An algorithm or a codec.** Functions that keep no state between calls, such as the tessellation of a path or the frames of a WebSocket.
- **A table.** Data that code reads as a whole, such as the descriptors of the command table.
- **A script library.** The functions behind one Luau table, with one function that registers them.

In C++ a component has a header, a source file and a test file with one root name. Large-Scale C++ defines the component as a header with its source file, and the BDE libraries give each component a test driver. The Google C++ Style Guide states the same pair, `foo_bar.h` and `foo_bar.cc` for the class `FooBar`. The reason is that a reader, the build, the layer check and the tests all work on one unit with one name.

The name of the file is the name of the component. The type `CommandJobs` lives in `command_jobs.h` and `command_jobs.cpp`. A reader who knows the type finds the file with no search, and a reader who sees the file knows its content. A name states no position in an older file and no kind of content. Names such as `session_part2`, `ui_misc`, `net_util` and `draw_helpers` name no component. A suffix such as `_draw` is correct only when the file holds a type or a function set of that name with its own header.

The comment at the top of the header states the purpose of the component in one sentence. It also states what does not belong in the file, as the Google guide asks of a file comment. A file fails this test when the sentence needs a list of unrelated things. A file with a true purpose of one sentence is complete at any length. The command table is one table, and the syntax checks of `ui_lint.cpp` are one analysis.

Two types share a file only for one of the four reasons that Large-Scale C++ gives:

- **Friendship.** One type needs private access to the other.
- **Cycle.** Each type needs the definition of the other.
- **Single solution.** The types form one answer that no user takes apart.
- **Small helper.** A very small type serves only the large one.

The member functions of one class stay in one source file. A file boundary has a use when it is also a boundary of access to state. When the functions of one class sit in several source files, each file still reads and writes each field. The reader of one file cannot tell which other file changes a field, and no file can state its thread or its owner. LLVM lets one header have several source files, and the `Sema` class of Clang has that form. This page does not take that form, for the reason above. When the functions of a class do not fit one purpose sentence, a part of its state becomes a type with its own files. The one exception is a file for one OS, as [Platform Files](#platform-files) describes.

A file holds source text of one language. Text of a second language is a file of that language, and the build embeds it. The reason is that the checker, the formatter and the editor of each language read only their own files. The build already embeds the WGSL library in this way.

## Header and Source

Each source file has a header with the same root name, and it includes that header first. The Google guide requires the pair, with exceptions for a test and for a file that holds only `main`. LLVM and rule SF.5 of the C++ Core Guidelines require the own header first. The reason is that the compiler then proves that the header needs no other include before it (rule SF.11).

A header is the interface of its component for other files. It shows the types and functions that users call, with the contract comment, and it shows nothing else. A header defines a function only when a template or a constant expression requires the definition, or when the body is a plain accessor. Logic in a header compiles again in each file that includes it, and each user then depends on the includes of that logic.

Private details have three places, and the reach of the detail decides the place:

- **One source file.** The detail goes into an unnamed namespace in that source file (rule SF.22, and Internal Linkage in the Google guide). LLVM prefers `static` for functions. This page takes the unnamed namespace for types and functions alike, because one form is simpler than two. No header holds an unnamed namespace (rule SF.21).
- **One module.** A detail that several source files or the tests of one module share goes into an internal header, `<component>_internal.h`, in the module folder. No file outside the module includes it. LLVM states this rule under the title Keep "Internal" Headers Private. Abseil reserves the word `internal` for the same purpose, and Qt uses the suffix `_p.h`. An internal header is an interface too. It declares functions and small types, and it does not show the fields of a type to each file of the module.
- **A public header that must hide a dependency.** The type keeps its fields behind a pointer to an implementation type that only the source file defines (rule I.27). `src/core/stores/metrics_store.h` hides DuckDB in this way. The form costs one allocation and one indirection, thus it serves a module boundary and not a small value type.

A file includes the header of each name that it uses, and it does not rely on an include inside another header. The Google guide states this as Include What You Use, and rule SF.10 states the same. The references disagree on forward declarations. The Google guide tells authors to avoid them, and LLVM and Chromium prefer them where a pointer or a reference is enough. This page permits a forward declaration only for a type of the same module, or for the implementation type of the header itself. The reason is specific to Caliper. `checkdeps` reads includes, and a forward declaration of a type of a later layer is a dependency that it cannot see. No two headers include each other, directly or through other headers.

Includes stand in four groups, in this order, with one empty line between groups:

1. The own header.
2. Headers of the project, each with its path from the `src/` root or its `<caliper/...>` spelling.
3. Headers of third-party libraries.
4. Headers of the standard library and of the OS.

This is the order of LLVM, with the most specific group first. The Google guide puts the standard library before the project. The LLVM order finds more faults, because a project header that lacks a standard include fails in the first file that includes it.

The layers limit the includes of a file to these headers:

- Its own header and the headers of its module, with the internal headers of that module.
- The public headers of a module of the same layer that the `DEPS` file of its module allows.
- The public headers of each layer before its layer, and the public headers of `sdk/`.
- The third-party and standard headers that its layer allows. A file of the headless builder includes no window, ImGui or renderer header.

A fragment that is not a translation unit has the suffix `.inc`, and it holds a table only. Code with logic lives in a source file with a header. The reason is that the language server compiles a source file and not a fragment.

## Order of a File

A header has this order:

1. The contract comment. It states the purpose, what does not belong in the file, the owner of the state, the thread and the error behavior.
2. `#pragma once`.
3. The includes, in their groups.
4. The forward declarations.
5. The namespace, with the types in the order of their dependencies.
6. The free functions that belong to a type, in the namespace of that type (rule C.5).

LLVM and Google both open a file with its comment. LLVM gives each file a comment, and Google needs none in a source file when its header has one. This page keeps a comment in each file, because a source file has design notes that do not belong in the interface. Both references use an include guard with a macro name, and rule SF.8 does too. This page keeps `#pragma once`, because each compiler of the project supports it and it cannot carry a wrong name.

Inside a class the public part stands first, then the protected part, then the private part. Inside each part the order is types and aliases, constants, factory functions, constructors and assignment, the destructor, other functions and data members. This is Declaration Order of the Google guide and rule NL.16.

A source file has this order:

1. A comment that states what the file implements, with the notes on its design that the header does not give.
2. The own header, then the other includes.
3. The namespace.
4. One unnamed namespace with constants, helper types and helper functions, each before its first use.
5. The definitions of the header, in the order of the header.
6. For a script library, the registration function.

A reader moves between a header and its source with one map when both have the same order.

## State and Ownership

Caliper App has a frame thread, a command worker and other threads with fixed sets of objects, as [Data Flow and Threads](data-flow-and-threads.md#thread-ownership-and-lock-rules) lists. A reader of one file must see who owns each object in it and which thread touches it. Three places state it, and a tool checks two of them.

**Owner.** The type of a member states the owner. A value member or a `std::unique_ptr` owns its object. A reference or a raw pointer does not own (rules R.3, R.20 and R.21, and Ownership and Smart Pointers in the Google guide). A `std::shared_ptr` needs a comment that names both owners and the reason that neither can own alone. A borrowed pointer that outlives one call needs a comment that names the event that ends the loan.

**Thread.** Each type has one of four forms, and its comment names the form. The Google guide requires this statement under Class Comments.

- **One thread.** One thread reads and writes the object. Most types have this form, and the frame thread is the usual owner.
- **Guarded.** A mutex guards the object. The mutex stands beside the data that it guards (rule CP.50), and each guarded member has `CALIPER_GUARDED_BY`.
- **Complete, then shared.** The object is built complete and then shared for reads only, such as the snapshot of a frame.
- **Message.** The object moves through a queue, and the sender keeps no reference.

Rule CP.3 gives the reason for the last two forms: threads share as little writable data as possible.

**Check.** [Thread Safety Annotations](code-conventions.md#thread-safety-annotations) gives the macros for a mutex and for a thread role. An owner with members that belong to one thread holds a `ThreadRole` of `src/protocol/base/thread_role.h`. In a Clang build, the compiler then refuses an access with no check. In each build, the role refuses another thread at run time. Where an owner has no role yet, only a comment states its thread. The command path has a check of its own. `CommandQueue` refuses a call from another thread at run time, and `DrainToken` is the proof at compile time that a call comes from the drain.

The shape of a file follows from these statements. A file holds the state of one owner on one thread. A type with two sides shows the sides in its declaration. `CommandJobs` shows the form: its drain functions take a `DrainToken`, and the jobs that a worker can take stand beside their mutex with a comment.

No file has a mutable variable at file level or at namespace level. A registry type with a stated thread form is the exception (rules I.2 and I.3).

## Platform Files

Property 8 of [System Architecture](system-architecture.md#architecture-properties) keeps OS code in platform folders and GPU code in adapter folders and backend files. This section gives the form of the files on each side of that boundary.

- **Shared header.** The header declares the operation with project types only. It includes no OS header and names no OS type. The LLVM Support Library has the same rule.
- **OS file.** One source file for each OS defines the operation. Its name ends in the OS: `_mac`, `_win`, `_linux`, `_posix` for what macOS and Linux share, and `_web` for the browser build. Each OS has one spelling. Chromium names its files in this way, and its build files select them.
- **Selection.** The `CMakeLists.txt` of the module lists the file under the condition of its OS. No condition in the code selects it.
- **Shared part.** The part that is the same on each OS stays in the shared source file, and an OS file holds only what differs. LLVM states this as No Duplicate Implementations.
- **Class with OS parts.** A class can keep its shared member functions in its source file and the functions that differ in the OS file. Chromium does this with `foo.cc` and `foo_win.cc`. State that only one OS needs stands behind a pointer to a type that the OS file defines.
- **Several implementations in one build.** The boundary is an abstract interface with a registry and one folder or file for each implementation. The graphics backends and the device adapters have this form, after Dawn.

Chromium permits a condition in shared code for a small difference. Property 8 does not, because a tool can check a rule with no exception. A condition inside a function body shows an operation that the platform interface lacks. The correction names the operation, declares it in the shared header and defines it once for each OS. The browser build is a platform by this rule, and a condition on `__EMSCRIPTEN__` is such an operation. A build switch that changes the fields of a type follows the same rule. The optional part is a type that exists or does not exist.

In Python one module selects the OS part at import, as `os.path` of the standard library selects `posixpath` or `ntpath`. In TypeScript a folder names the environment, as Visual Studio Code does with `common`, `browser` and `node`. In Rust the condition stands where the module is declared, as the `sys` modules of the standard library show.

## Logic by Layer

A behavior that must be correct sits in the lowest layer whose dependencies cover it, as [Extension Rules](system-architecture.md#extension-rules) states. The test for a function is one question: can it run in the headless builder, with no window and no ImGui context? If it can, it does not belong in a file that draws.

A decision and its draw are thus two components:

- **Model.** A type with state and operations. It takes data and answers with data: the new state and the commands to submit. It includes no ImGui header, and its test is a plain unit test.
- **View.** A function that reads the model or the snapshot, draws it, and turns input into one call of the model or one command. It computes no next state.

Chromium has this form for dialogs. `ui::DialogModel` holds the data and the behavior of a dialog with no dependency on a toolkit, and a host class of the toolkit shows it. Visual Studio Code keeps its dialog service in its `platform` layer with a test implementation. The pattern has the names Humble Object and Presentation Model. The command path of [System Architecture](system-architecture.md#command-path) applies the same idea to state changes.

An immediate-mode interface invites the opposite form, because the draw function sees the click. Thus a draw function ends at "submit this command" or "call this model operation".

Two examples show how Caliper App separates a decision from its view.

- **Approvals.** `src/core/commands/` holds the pending requests, the decision and the lasting rules, and their tests need no window. `src/app/builder/approval_cards.cpp` holds two components. The first is the card model, which needs a session and makes no ImGui call. The second is the tray that draws the cards. The header of the model includes ImGui through `diff_card.h`. By this page the model has its own header with no ImGui include. It moves to `core` if a second client shows the same cards.
- **Save prompt.** `src/app/builder/save_prompt.cpp` keeps the pending action and sends the question to `src/app/builder/save_prompt_view.cpp`. The view hides the question while the name dialog is open. It returns an optional answer. The headless test in `src/app/builder/tests/test_save_prompt.cpp` checks that Cancel drops only the pending action.

## Python Files

A module is the unit, and its name is the name of its content. PEP 8 defines the public interface of a package: a documented name is public, and a name with a leading underscore is internal. A module that a user imports by name has a public name. Each other module has a leading underscore, as most of Caliper Py already has.

The file `__init__.py` of a package is its public interface. It holds the imports of the public names and one `__all__` list, and it holds no state and no implementation. The public functions live in modules by area. The `httpx` package has this form: each module has a leading underscore, and `__init__.py` is about one hundred lines of imports and `__all__`. The reason is that a reader sees the whole interface on one screen, and a change to an implementation does not touch the interface file.

A module has the order of PEP 8 and PEP 257:

1. The module docstring, which states the purpose and lists the public names.
2. `from __future__` imports.
3. `__all__`.
4. Imports in three groups: the standard library, third-party packages, modules of the project.
5. Constants.
6. Public classes and functions.
7. Private helpers.

An import stands at the top of the module. An import inside a function is correct only for an optional dependency that the base of Caliper Py must not require. A comment states that reason. A lock stands beside the module state that it guards. The docstring of a function names its thread when the caller does not choose it.

A check of the OS stands in one module for each concern, and other modules call that module. Import Linter checks the layers of the package. A test file is `test_<module>.py`. The name of a test leaves out the leading underscore of a private module, thus `test_wire.py` proves `_wire.py`. A tool under `tools/` is a module of a package that runs with `python -m`, and it changes no import path.

## TypeScript Files

A module exports one thing or one closed set of things with one purpose, and its file has that name in lower case with dashes. The Google TypeScript Style Guide writes file names with underscores, and the Angular style guide writes them with dashes. This page takes the dashes, which the product files already have. The Google guide gives the order of a file: the file comment, the imports, the implementation. The same guide forbids default exports. A default export is correct only where a host requires it, such as the entry of a notebook widget or a Playwright configuration.

A name that the module does not export is private. The file `index.ts` of Caliper JS is its public interface. Caliper Web imports Caliper JS by its package name and never by a relative path that leaves `web/`. The reason is the same as for C++ includes that climb out of a folder: the boundary check must see each dependency.

Code that needs the page, a worker or Node sits in a folder or a file that names that environment. Visual Studio Code organizes its source this way. Inside each layer, the code sits in folders for its target environment, such as `common`, `browser` and `node`.

A test of one module is `<module>.spec.ts` for a browser test and `<module>.node.ts` for a Node test. A test that spans modules has the name of the behavior that it proves.

## Luau Files

A piece is one folder, `pieces/<name>/<version>/`, with `piece.toml`, its WGSL programs and an optional `ui.luau`. The folder is the unit, and the manifest names the piece. The sandbox of a piece gives no `require`, thus the interface of a piece is one Luau file.

A Luau file has the order of the Roblox Lua Style Guide, without the items that only Roblox has:

1. `--!strict`.
2. A comment that states what the piece shows and which sources it reads.
3. Constants.
4. State that persists between frames.
5. Local functions, each before its first use.
6. The `draw` function.
7. The returned table.

A function that two pieces need is a host module, and no piece copies it. A host module is a `.luau` file that the build embeds. It is not a string in a C++ source file, by the rule of one language for each file. The type declarations of the functions that a piece can call are `.d.luau` files by the same rule. The strict check of a piece is the tool for Luau, and it reads each such file.

## WGSL Files

WGSL defines no import between files, thus Caliper composes a program. Each file states what it needs in one place. A piece names its library modules in `piece.toml` and calls them with a qualified name such as `camera::clip`. A built-in program lists its files in `src/gpu/shaders/manifest.json`. The shader library of Bevy is the reference for the form. Its types, bindings and functions have separate files, and each file imports what it needs by name. Bevy now writes these files in WESL, which adds imports to WGSL.

A file is one of three units. A program file of a piece has the name of its role: `derive.wgsl`, `draw.wgsl` or `common.wgsl`. A library module is `lib/<module>/<version>.wgsl`. A built-in shader has the name of its program.

A WGSL file has this order:

1. A comment that states the purpose, the inputs and the outputs.
2. Constants.
3. Structs.
4. Bindings, where the file declares them.
5. Helper functions.
6. Entry points.

A reader thus finds the entry points at one place in each file. The naga driver and the WGSL library check each file.

## Rust Files

A module is a file, as The Rust Programming Language describes. The file `lib.rs` or `main.rs` holds the crate comment, the `mod` lines and the public exports. Each component is a module with its name. An item is private until another module needs it, and then it is `pub(crate)`. The rust-analyzer style guide gives the order of a module: the most important item first, and public items before private ones. Unit tests sit in a `tests` module of the same file under `#[cfg(test)]`. Tests of the public interface sit in the `tests` folder of the crate.

## Test Files

[Test Structure](testing.md#test-structure) gives the folders. A module keeps its unit tests in `src/<layer>/<module>/tests/`. Chromium, Abseil and the BDE libraries keep a test beside the file that it proves, and LLVM keeps a mirror of the library folders. This page adds the rule for one file.

A unit test file proves one product file and has its name: `tests/test_<file>.cpp` proves `<file>.cpp`. A reader finds the proof of a file with no search, and a product file with no test file is visible in a folder list. When a product file splits, its test file splits along the same line. If the test file cannot split, the new files still share state, and the split line is wrong.

A unit test includes the public header of its component. It includes the internal header only when it proves an internal part. A test that needs the fields of a type shows that the type has no interface for its behavior.

A test that proves a behavior through a public interface, or across several files, has the name of that behavior. It stays whole when a product file splits, because the split does not change the behavior. A component that is itself a public interface, such as the package module of Caliper Py, has this test as its proof.

A test that spans modules sits in `tests/<kind>/` and has the name of the behavior that it proves, such as the approval path. The rules of this page for unit, name, order and platform apply to test files too.

### Test File and Test Run Report

Use the [Reach of Checks](ci.md#reach-of-checks) inventories and [CMake membership lists](setup-and-build.md#unused-code-checks) from the same revision.
Run `npm ci` at the repository root for the TypeScript compiler.
Supply each build folder with a CMake codemodel or its exported list.

<!-- recipe -->
```sh
python -m tools.ci.report_test_runs --reach inventories --build members/Linux.txt \
    --coverage native.json --coverage python.json
```

Repeat `--build` for other platforms.
The report lists product files by module in `src/`, `sdk/` and `web/`.
It uses the wheel packages and the TypeScript projects for package sources.
The test inventories supply the CTest registrations and the pytest, Node and Playwright selections.
A test file outside these registrations has a separate entry.
If a platform inventory is absent, the report leaves that registration open.

The report lists open cases when a test name cannot identify one product file.
A behavior test can prove a public interface without the name of the file.

For the same run, supply the full JSON exports from `llvm-cov export` and `coverage json`.
Use the checkout of the run for absolute paths.
The report combines native instantiations at one source range.
A Python function needs a separate statement in its body to show a call.
The report excludes test code and the diagnostic code of test macros.

You can also supply the tab-separated table of definitions without a run.
Keep the Mac table `never-run-mac.tsv` beside its `results/definition-evidence.tsv` file.
That file identifies definitions without counters in files that have profiles.

The report identifies gaps in inventories and coverage data.
If you omit `--coverage`, the report identifies the gap and still lists files.
No entry changes the exit status.

## Split of a File

A size starts no split. One of these findings does:

- **Two purposes.** The purpose sentence needs a list of unrelated things.
- **Separate state.** Two parts read and write separate fields or separate file-level data.
- **Separate changes.** The history shows that different kinds of change touch different parts.
- **A dependency of one part.** One part needs ImGui, an OS header or the script engine, and the rest does not. The rest then cannot move to an earlier layer or run in a test with no window.
- **Two threads.** Parts of the file run on different threads.
- **A hidden component.** A part has users outside the file, or a test wants to name it, and it has no header.

The Single Responsibility Principle states the first three findings as one rule: a module has one reason to change. The Common Closure Principle adds that classes that change together stay together. On the Criteria To Be Used in Decomposing Systems into Modules gives the older form: a module hides one design decision.

These findings keep a file whole. A Philosophy of Software Design gives the first three as its reasons to bring code together:

- The parts share information, such as one invariant or one set of fields.
- The parts together have a simpler interface than each part alone.
- A split repeats code in both parts.
- The file is one table or one library that is long because its subject is long.

The split line is the place where the interface between the parts is smallest. Each new file gets a header. If the new header must show the fields of the old type, the line is wrong or the state must move first. A split thus has this order:

1. Name the components of the file and the state of each.
2. Give each piece of shared state one owner. A set of fields with enter and leave operations becomes a type.
3. Move each component to a file with its name, with its header and its test file. A move changes no behavior.
4. Leave the owner of the remaining state in the original file.

A split that moves member functions of one class to a second source file skips steps 1 and 2. It changes the length of a file and not its structure.

## Worked Examples

### Host Modules

A host module is a Luau library that each piece can call. Caliper has six: `state_typed`, `axis`, `colorbar`, `legend`, `class_bars` and `tensor_view`. The component is in `src/runtime/interface_engine/`. It broke the rule of one language for each file.

**State before.** `ui_host_modules.cpp` held the text of each module as a C++ string. The code that compiles and installs the modules stood after the strings, and the file had no comment at its top. Two headers, `ui_defs.h` and `ui_audio_defs.h`, held the type declarations of the functions that a piece can call, as strings too. An editor thus showed about 3,300 lines of Luau as C++ text. The test that checks the modules stood in `test_ui_furniture.cpp`, and no product file has that name.

**State after.** Each module is a file with its name in `host_modules/`, such as `host_modules/axis.luau`. The declarations are `ui_defs.d.luau` and `ui_audio_defs.d.luau`, and each one has the root name of its header. The build embeds these files with `cmake/embed_text.cmake`. `luau_text.cmake` lists them once, and the native build and the browser build both use that list.

The C++ files follow the other rules of this page:

- **Purpose.** `ui_host_modules.cpp` keeps the table of the modules, the compile step and the install function. Its top comment states this purpose in one sentence and says that the text of a module does not belong there.
- **Private details.** `ui_host_modules_internal.h` declares the text of each module. Only `ui_host_modules.cpp` and the generated source include it, thus `ui_host_modules.h` shows no new name.
- **Test.** `src/runtime/interface_engine/tests/test_ui_host_modules.cpp` has the name of the source file. It runs the strict check of a piece on each module and on the declarations.

The bytes that the build embeds are the bytes of the old strings, thus the change has no effect on a piece. A change of the language of a file and a change of its content are two changes, and each one is easy to judge alone.

## Checks and Judgment

A tool checks a rule where a tool can decide it. A person judges the rest in the pull request. No check counts lines, functions or files.

<!-- by hand: The table assigns each rule to the tool that checks it. No source declares this assignment. -->
| Rule | Tool |
|---|---|
| Layer order, module directions and the public interface of a module | `checkdeps` with the `DEPS` files and the `PUBLIC_HEADER` property |
| A header compiles alone | The compiler, when the own header stands first in its source |
| A guarded member | Clang Thread Safety Analysis with `-Werror=thread-safety`, and ThreadSanitizer at run time |
| A member of one thread, where its owner holds a `ThreadRole` | Clang Thread Safety Analysis with `-Werror=thread-safety`, and `ThreadRole::check` at run time |
| No new OS, GPU or browser condition in shared code | The platform check of [CI](ci.md#source-boundaries) |
| Each source file belongs to a target | The target check of [CI](ci.md#unused-code) |
| Python layers | Import Linter |
| Import order in new Python files | Ruff (I) |
| TypeScript boundaries | ESLint `import/no-restricted-paths` |
| Luau strict mode and piece rules | The strict check of a piece |
| WGSL validity | The naga driver and the WGSL library |
| Unused code | Vulture and knip |

These points need a person:

- The purpose sentence is true, and the file holds nothing else.
- The name of the file is the name of its component.
- Two types that share a file have one of the four reasons.
- The logic sits in the lowest layer that can hold it, and a draw function computes no next state.
- The owner and the thread in a comment are true.
- A split follows the smallest interface, and a file that stays whole has one purpose.
