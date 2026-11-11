# Repository Guidelines

## Project Structure & Module Organization

This is a C/POSIX distributed map-processing system. `manager_node/` registers workers and lends them to masters; `worker_node/` executes tasks; `master_node/master.c` (the master) partitions input and coordinates work. Shared socket helpers live in `common/`; the node Makefiles compile them from there through `VPATH`, so there are no copies in the node directories. Protocol constants live in `manager_node/manager.h` and `worker_node/worker.h`. `programs/` contains example processing programs and scripts. `input/` provides sample inputs, and `output/` contains their expected output blocks. `socket_examples/` holds standalone networking examples. `docs/` contains the assignment statements and description of this practical project, along with local build notes. Consult those documents for the project requirements and expected behavior.

## Build, Test, and Development Commands

Use Linux or WSL with GCC, GNU Make, POSIX sockets, and pthreads. From the repository root:

```sh
make -C manager_node
make -C worker_node
make -C master_node
make -C programs
```

These build `manager`, `worker`, `master`, and the example C programs in their respective directories. Run `make -C <directory> clean` to remove that module's build products. The root `Makefile` builds (`make`) or cleans (`make clean`) `manager_node`, `worker_node`, and `master_node`; it does not include `programs`, which must still be built with `make -C programs`.

For a local smoke test, run each process in a separate terminal, keeping the repository root as the working directory:

```sh
./manager_node/manager 12345
./worker_node/worker localhost 12345
mkdir -p results
./master_node/master localhost 12345 1 26 input/abecedario.txt results programs/swap_case.py
```

`programs/swap_case.py` needs no build step. Write new results to `results/` (ignored by git) rather than `output/`, which holds the reference results.

Start additional workers before increasing the master's worker-count argument.

## Coding Style & Naming Conventions

Follow the surrounding C style: four-space indentation, braces on the declaration/control line, and descriptive function and variable names. Use English names for all variables, functions, structures, and other project-defined identifiers, following `snake_case`. Migrate existing Spanish identifiers within each approved refactoring increment. Keep declarations in matching `.h` files. Makefile recipes require tabs. Builds use `-Wall`; resolve warnings introduced by changes. No formatter or linter configuration is provided. Check socket return values, release allocated memory, close descriptors, and preserve network byte-order conversions.

## Code Comment Conventions

Write all code comments and section titles in English. `manager_node/manager.c` is the reference for the style:

- Every `.c` file starts with a short header comment stating what the node does and its role in the system.
- Sections group several related functions that share one responsibility. A banner is a `// ` line of 75 dashes, a sentence-case title (`// Worker reservation`), optionally an empty `//` line plus one to four lines describing how that part works, and a closing dash line. Do not add END OF lines, banners around a single function, or a banner around `main`, which goes last.
- Function comments state only what the signature does not: the return and error contract, ownership of memory and descriptors, and preconditions.
- Inline comments explain why, not what: non-obvious constraints, protocol rules and workarounds. Do not restate the code, narrate common idioms such as EINTR retry loops, or refer to earlier versions of the code.

Avoid unrelated code changes when documenting existing behavior.

## Testing Guidelines

Reusable integration tests exist in `tests/test_failures.py` using Python standard-library `unittest`; no coverage threshold is configured. Validate changes with a clean build and local integration runs. Compare output chunks against the expected transformation; exercise multiple workers, different block sizes, invalid arguments, and disconnected peers when relevant. Use a fresh output directory for repeatable comparisons. Document commands and observed results in the pull request.

## Commit & Pull Request Guidelines

No strict commit format is enforced. Use short, imperative subjects describing the affected behavior. Keep changes focused. Pull requests should explain the problem, affected components, validation commands/results, and any protocol changes; link related issues when available. Avoid incidental generated binaries, object files, or test output changes.


## Human-in-the-Loop Approval

Before modifying repository files, review the relevant code, explain the findings, and propose the specific changes. Wait for explicit user approval before applying them. Read-only inspection may proceed without approval. An explicit request to apply a specific change authorizes that change; keep edits within the approved scope and request approval for additional fixes.

## Code Quality for a Professional Portfolio

This repository will be published on GitHub as a professional portfolio. Both
refactorings and new work must prioritize a first-time reader: the flow,
responsibilities and contracts must be explicit, without requiring prior
knowledge of the implementation.

- Use meaningful, explicit names for variables, functions and structures.
  Avoid ambiguous abbreviations, generic names and mixing languages within an
  identifier. Keep `snake_case` and a vocabulary consistent with the component;
  propose renames of existing names within each increment.
- Write small functions with a single responsibility and a consistent level of
  abstraction. Extract operations that make sense on their own, without imposing
  an arbitrary line limit or fragmenting the code into unnecessary wrappers.
- Make `main` and the main handlers express the high-level flow. Separate
  configuration, communication, scheduling or execution, and resource release.
  Use `static` functions for internal details and headers for interfaces that
  must be shared.
- Apply KISS: keep the structure clear, clean and simple. Preserve the current
  separation between master, manager, worker and common utilities. Create new
  modules or abstractions only when they simplify a real responsibility.
- Write comments in English that explain reasons, decisions, technical
  constraints and non-intuitive solutions. Document resource ownership and
  lifetime, special states and protocol contracts when relevant. Avoid narrating
  obvious statements or using comments to make up for confusing names. Fix
  outdated comments within the approved scope.
- Separate responsibilities visually with sections that group several related
  functions, using the format defined above; never one section per function or
  a section around `main`.
- Keep formatting consistent: four spaces, braces on the same line, spaces
  around operators and readable control blocks. Avoid packing a check,
  diagnostic, cleanup and return into a single line.
- Make error contracts explicit, along with who releases memory, descriptors
  and reservations. Do not hide behavior changes inside a style cleanup.

## Incremental Refactoring

1. Before starting a refactoring, review the code and the assignment statements
   in `docs/`, identify components, dependencies and constraints, and present a
   proposed structure. In each increment, review the affected part again.
2. Prioritize `master_node/master.c`, `manager_node/manager.c` and
   `worker_node/worker.c`. Any required change to headers, utilities or tests
   must be part of the proposed scope. Respect the restrictions on supplied
   material, in particular `srv_addr_arr.c` and `srv_addr_arr.h`.
3. Explain the findings, the affected files and responsibilities, the concrete
   changes and how they will be verified. Wait for the user's confirmation or
   explicit instructions before applying each increment; approving one does not
   authorize the next.
4. Keep each increment small and reviewable. Preserve behavior, protocol,
   arguments and results during a structural refactoring. Report detected bugs
   and pending features separately and ask for approval to fix or implement
   them.
5. Verify each code increment with a clean build and the relevant integration
   tests. Review the existing tests in `tests/` and their dependencies on
   diagnostic messages before changing those messages. Report what was checked,
   the results and the limitations; do not claim a test passed without running
   it.
6. When an increment is finished, summarize the result and propose the next
   one, waiting for the user's confirmation. Apply the same criteria to all new
   functionality.

## English Language Policy

All project-defined variable, function, structure, and other code identifiers must
be in English. Code comments, section titles, runtime messages, and new test
documentation must also be in English. Use consistent terminology across the
components. Existing code must be migrated incrementally within the approved
scope, including previously refactored sections when their revision is approved.
Preserve externally defined API names and protocol values required for compatibility.
User-facing explanations in this chat may remain in Spanish.

## Reusable Tests and Validation Records

- Keep every new test or verification script written for this project in `tests/`
  so it can be rerun without reconstruction. Reuse existing cases rather than
  duplicating them. Do not leave the only copy of a test in a temporary directory.
- Document prerequisites, commands, scenarios, and expected outcomes under
  `tests/`. Record the actual results of checks performed for each increment,
  distinguishing executed checks from proposed checks.
- Record compiler warnings and relevant test limitations. A passing integration
  test verifies the exercised scenario, not every failure path.
- Keep generated executables, input/output fixtures created at runtime, and raw
  logs in isolated temporary directories; record useful artifact paths, but do not
  rely on their persistence as the only validation record. Do not commit generated
  build products or execution artifacts.
- When changing runtime messages, review and update affected log assertions within
  the approved scope while preserving the behavior those assertions verify.

## Runtime Observability

- Preserve console output that makes execution progress and control flow visible.
  Do not remove useful diagnostics merely to shorten or clean up the code.
- Prefix every project-authored runtime message with its emitting component in
  uppercase square brackets: `[MANAGER]`, `[WORKER]`, or `[MASTER]`. Use the same prefix
  for informational messages, errors, and continuation lines.
- Write clear, specific English messages stating the event or operation, relevant
  context, and outcome. Include worker addresses, task or block identifiers, file
  paths, or counts when they help explain the event.
- Make meaningful transitions observable: connection, registration, reservation,
  task assignment, completion, failure, reassignment, and resource release.
  Describe confirmed outcomes accurately; do not announce success before checking
  the operation's result.
- Send normal progress to standard output and errors to standard error. Preserve
  the processing program's output files: diagnostics must not contaminate task data.
- Prefer concise event messages over narration of individual instructions. When
  revising calls to supplied utilities that print their own output, inspect their
  formatting and modification restrictions rather than changing protected code.
## Deferred Work and TODO Markers

- Mark every postponed task or known unresolved defect with `TODO` in an English
  comment next to the affected code. Explain what remains, why it matters, and
  the constraint or dependency preventing completion. Do not leave vague markers.
- If no code location applies, put the `TODO` in the relevant project document
  and identify the affected file, function, or component.
- Keep a matching entry in the increment's validation record when work is deferred,
  so its location, context, and remaining action are easy to find.
- Remove or update a `TODO` when its work is completed. Historical validation
  records may retain earlier results, but must link to the subsequent resolution.
