# Repository AGENTS.md

## Project Scope

- This repository is a C++ logging project built with CMake.
- Third-party dependencies are managed through `vcpkg.json`.
- Current external dependencies include `fmt`, `zlib`, and `zstd`.

## Build And Tooling

- Prefer the existing CMake workflow already used by the repository.
- Keep dependency management in `vcpkg.json`; do not add ad-hoc local third-party copies when `vcpkg` already provides the library.
- When updating build files, preserve the current manifest-based setup.

## Naming Conventions

- Type names use `PascalCase`.
- Member functions use `PascalCase`.
- Member variables use trailing underscore style, for example `scheduled_tasks_`.
- Private helper functions follow normal function naming and do not add an extra trailing underscore, for example `RunLoop` and `ScheduleTask`.

## Resource Management

- When introducing resource acquisition and release logic, first evaluate whether the resource can be managed through RAII.
- Prefer RAII wrappers such as smart pointers with custom deleters over manual create/free or init/destroy pairing.
- Avoid designs that rely on remembering a matching release call in every control path.
- Exception paths must not leak resources.

## Compression And Streaming Interfaces

- Treat compression implementations as stateful streaming objects unless the design is explicitly changed.
- Keep stream lifecycle semantics explicit in the interface, including reset and finish behavior.
- Do not hide stream-boundary decisions behind unclear implicit behavior when explicit control is available.

## Code Changes

- Keep changes minimal and directly related to the current task.
- Match the existing repository structure and style before introducing new abstractions.
- Prefer extending existing modules over creating parallel duplicate paths.
- Add brief comments for third-party APIs and custom helper functions when their intent is not obvious, so the code is easier to review later.
