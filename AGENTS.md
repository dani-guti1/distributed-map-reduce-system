# Repository Guidelines

## Project Structure & Module Organization

This is a C/POSIX distributed map-processing system. `manager_node/` registers workers and assigns them to clients; `worker_node/` executes tasks; `client_node/map.c` partitions input and coordinates work. Shared socket helpers live in `common/`; check corresponding copies or links in node directories when changing interfaces. `programas/` contains example processing programs and scripts. `entrada/` provides sample inputs, and `salida/` contains example output chunks. `ejemplos_sockets/` holds standalone networking examples. `docs/` contains the assignment statements and description of this practical project, along with local build notes. Consult those documents for the project requirements and expected behavior.

## Build, Test, and Development Commands

Use Linux or WSL with GCC, GNU Make, POSIX sockets, and pthreads. From the repository root:

```sh
make -C manager_node
make -C worker_node
make -C client_node
make -C programas
```

These build `manager`, `worker`, `map`, and the example C programs in their respective directories. Run `make -C <directory> clean` to remove that module's build products. There is no root Makefile.

For a local smoke test, run each process in a separate terminal, keeping the repository root as the working directory:

```sh
./manager_node/manager 12345
./worker_node/worker localhost 12345
./client_node/map localhost 12345 1 26 entrada/abecedario.txt salida programas/swap_case
```

Start additional workers before increasing the client's worker-count argument.

## Coding Style & Naming Conventions

Follow the surrounding C style: four-space indentation, braces on the declaration/control line, and descriptive function and variable names. Prefer existing `snake_case` conventions for new interfaces; retain established Spanish names when modifying existing code. Keep declarations in matching `.h` files. Makefile recipes require tabs. Builds use `-Wall`; resolve warnings introduced by changes. No formatter or linter configuration is provided. Check socket return values, release allocated memory, close descriptors, and preserve network byte-order conversions.

## Code Comment Conventions

Write comments in Spanish. Prefer several short comments that break operations into understandable steps over long paragraphs. Explain intent, data transformations, ownership, and important conditions without narrating every statement. Use uppercase section titles and preserve code indentation. Counts below refer to asterisks, excluding the `// ` prefix:

- Standard sections: open with a line of exactly 68 asterisks, followed by a title prefixed with 13 asterisks. Before the closing line of 68 asterisks, add a line prefixed with 13 asterisks describing the completed section, such as `HASTA AQUI LA PREPARACION DE LAS TAREAS`.
- Compact sections: start with 24 asterisks followed by the descriptive title; close with a line of exactly 90 asterisks.
- Large operations or major loops: use a three-line banner. The first and third lines contain exactly 85 asterisks; the middle line centers the uppercase title between asterisks, keeping its content 85 characters wide.

Apply these formats to new or revised sections; avoid unrelated code changes when documenting existing behavior.

## Testing Guidelines

No automated test framework or coverage threshold is configured. Validate changes with a clean build and local integration runs. Compare output chunks against the expected transformation; exercise multiple workers, different block sizes, invalid arguments, and disconnected peers when relevant. Use a fresh output directory for repeatable comparisons. Document commands and observed results in the pull request.

## Commit & Pull Request Guidelines

History currently contains only `primer commit`, so no established commit format exists. Use short, imperative subjects describing the affected behavior. Keep changes focused. Pull requests should explain the problem, affected components, validation commands/results, and any protocol changes; link related issues when available. Avoid incidental generated binaries, object files, or test output changes.


## Human-in-the-Loop Approval

Before modifying repository files, review the relevant code, explain the findings, and propose the specific changes. Wait for explicit user approval before applying them. Read-only inspection may proceed without approval. An explicit request to apply a specific change authorizes that change; keep edits within the approved scope and request approval for additional fixes.
