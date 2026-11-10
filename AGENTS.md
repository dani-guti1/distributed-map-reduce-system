# Repository Guidelines

## Project Structure & Module Organization

This is a C/POSIX distributed map-processing system. `manager_node/` registers workers and assigns them to clients; `worker_node/` executes tasks; `master_node/master.c` (the master) partitions input and coordinates work. Shared socket helpers live in `common/`; check corresponding copies or links in node directories when changing interfaces. `programas/` contains example processing programs and scripts. `entrada/` provides sample inputs, and `salida/` contains example output chunks. `ejemplos_sockets/` holds standalone networking examples. `docs/` contains the assignment statements and description of this practical project, along with local build notes. Consult those documents for the project requirements and expected behavior.

## Build, Test, and Development Commands

Use Linux or WSL with GCC, GNU Make, POSIX sockets, and pthreads. From the repository root:

```sh
make -C manager_node
make -C worker_node
make -C master_node
make -C programas
```

These build `manager`, `worker`, `master`, and the example C programs in their respective directories. Run `make -C <directory> clean` to remove that module's build products. The root `Makefile` builds (`make`) or cleans (`make clean`) `manager_node`, `worker_node`, and `master_node`; it does not include `programas`, which must still be built with `make -C programas`.

For a local smoke test, run each process in a separate terminal, keeping the repository root as the working directory:

```sh
./manager_node/manager 12345
./worker_node/worker localhost 12345
./master_node/master localhost 12345 1 26 entrada/abecedario.txt salida programas/swap_case
```

Start additional workers before increasing the client's worker-count argument.

## Coding Style & Naming Conventions

Follow the surrounding C style: four-space indentation, braces on the declaration/control line, and descriptive function and variable names. Use English names for all variables, functions, structures, and other project-defined identifiers, following `snake_case`. Migrate existing Spanish identifiers within each approved refactoring increment. Keep declarations in matching `.h` files. Makefile recipes require tabs. Builds use `-Wall`; resolve warnings introduced by changes. No formatter or linter configuration is provided. Check socket return values, release allocated memory, close descriptors, and preserve network byte-order conversions.

## Code Comment Conventions

Write all code comments and section titles in English. Prefer several short comments that break operations into understandable steps over long paragraphs. Explain intent, data transformations, ownership, and important conditions without narrating every statement. Use uppercase section titles and preserve code indentation. Counts below refer to asterisks, excluding the `// ` prefix:

- Standard sections: open with a line of exactly 68 asterisks, followed by a title prefixed with 13 asterisks. Before the closing line of 68 asterisks, add a line prefixed with 13 asterisks describing the completed section, such as `END OF TASK PREPARATION`.
- Compact sections: start with 24 asterisks followed by the descriptive title; close with a line of exactly 90 asterisks.
- Large operations or major loops: use a three-line banner. The first and third lines contain exactly 85 asterisks; the middle line centers the uppercase title between asterisks, keeping its content 85 characters wide.

Apply these formats to new or revised sections; avoid unrelated code changes when documenting existing behavior.

## Testing Guidelines

Reusable integration tests exist in `tests/test_failures.py` using Python standard-library `unittest`; no coverage threshold is configured. Validate changes with a clean build and local integration runs. Compare output chunks against the expected transformation; exercise multiple workers, different block sizes, invalid arguments, and disconnected peers when relevant. Use a fresh output directory for repeatable comparisons. Document commands and observed results in the pull request.

## Commit & Pull Request Guidelines

History currently contains only `primer commit`, so no established commit format exists. Use short, imperative subjects describing the affected behavior. Keep changes focused. Pull requests should explain the problem, affected components, validation commands/results, and any protocol changes; link related issues when available. Avoid incidental generated binaries, object files, or test output changes.


## Human-in-the-Loop Approval

Before modifying repository files, review the relevant code, explain the findings, and propose the specific changes. Wait for explicit user approval before applying them. Read-only inspection may proceed without approval. An explicit request to apply a specific change authorizes that change; keep edits within the approved scope and request approval for additional fixes.

## Calidad del código para portfolio profesional

Este repositorio se publicará en GitHub como portfolio profesional. Tanto las
refactorizaciones como los próximos avances deben priorizar a quien lee el código
por primera vez: el flujo, las responsabilidades y los contratos deben resultar
explícitos, sin exigir conocimiento previo de su implementación.

- Usar nombres significativos y explícitos para variables, funciones y estructuras.
  Evitar abreviaturas ambiguas, nombres genéricos y mezclas de idiomas dentro de un
  mismo identificador. Mantener `snake_case` y un vocabulario consistente con el
  componente; proponer los cambios de nombres existentes dentro de cada incremento.
- Escribir funciones pequeñas con una sola responsabilidad y un nivel de
  abstracción coherente. Extraer operaciones con sentido propio, sin imponer un
  límite arbitrario de líneas ni fragmentar el código en envoltorios innecesarios.
- Hacer que `main` y los manejadores principales expresen el flujo de alto nivel.
  Separar configuración, comunicación, planificación o ejecución y liberación de
  recursos. Usar funciones `static` para detalles internos y cabeceras para las
  interfaces que deban compartirse.
- Aplicar KISS: mantener una estructura clara, limpia y simple. Conservar la
  separación actual entre cliente, manager, worker y utilidades comunes. Crear
  nuevos módulos o abstracciones solo cuando simplifiquen una responsabilidad real.
- Escribir comentarios en inglés que expliquen porqués, decisiones, restricciones
  técnicas y soluciones poco intuitivas. Documentar propiedad y duración de los
  recursos, estados especiales y contratos del protocolo cuando sean relevantes.
  Evitar narrar instrucciones evidentes o usar comentarios para suplir nombres
  confusos. Corregir comentarios obsoletos dentro del alcance aprobado.
- Separar visualmente responsabilidades mediante secciones claras, respetando los
  formatos de comentarios definidos arriba, sin añadir un banner a cada instrucción.
- Mantener formato consistente: cuatro espacios, llaves en la misma línea,
  espacios alrededor de operadores y bloques de control legibles. Evitar acumular
  comprobación, diagnóstico, limpieza y retorno en una sola línea.
- Hacer explícitos los contratos de error y quién libera memoria, descriptores y
  reservas. No ocultar cambios de comportamiento dentro de una limpieza de estilo.

## Refactorización incremental

1. Antes de iniciar la refactorización, revisar el código y los enunciados de
   `docs/`, identificar componentes, dependencias y restricciones, y presentar una
   estructura propuesta. En cada incremento, revisar de nuevo la parte afectada.
2. Priorizar `master_node/master.c`, `manager_node/manager.c` y `worker_node/worker.c`.
   Cualquier cambio necesario en cabeceras, utilidades o pruebas debe figurar en
   el alcance propuesto. Respetar las restricciones del material proporcionado,
   en particular `srv_addr_arr.c` y `srv_addr_arr.h`.
3. Explicar los hallazgos, los archivos y responsabilidades afectados, los cambios
   concretos y cómo se comprobarán. Esperar confirmación u órdenes explícitas del
   usuario antes de aplicar cada incremento; la aprobación de uno no autoriza el
   siguiente.
4. Mantener cada incremento pequeño y revisable. Preservar comportamiento,
   protocolo, argumentos y resultados durante una refactorización estructural.
   Presentar errores detectados y funcionalidades pendientes por separado y pedir
   aprobación para corregirlos o implementarlos.
5. Verificar cada incremento de código con compilación limpia y las pruebas de
   integración pertinentes. Revisar las pruebas existentes en `tests/` y sus
   dependencias de mensajes de diagnóstico antes de modificar esos mensajes.
   Informar qué se comprobó, los resultados y las limitaciones; no afirmar que una
   prueba pasó sin ejecutarla.
6. Al terminar un incremento, resumir el resultado y proponer el siguiente,
   esperando la confirmación del usuario. Aplicar estos mismos criterios a toda
   funcionalidad nueva.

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
