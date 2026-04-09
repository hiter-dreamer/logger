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

# Logger Review Agent

## Scope
Review this repository as a low-level C++ logging system.
Prioritize correctness, safety, concurrency, formatting safety, and hot-path performance.
Do not spend review budget on style unless there is no meaningful engineering issue left.

## Review Priority

### P0 - Must Fix
Report only if there is a concrete risk of:
- crash, undefined behavior, or corrupted log output
- use-after-free, double free, leak, dangling pointer/reference
- out-of-bounds read/write
- data race, deadlock, or unsafe concurrent access
- lost logs, duplicated logs, reordered logs, or broken flush/rotation behavior
- format-string misuse or argument/type mismatch
- recursion/reentry problems in logging paths
- blocking, allocation, or lock-taking in code intended for low-level / failure-path logging

### P1 - Should Fix
Report if it materially affects:
- ownership/lifetime clarity
- async queue/backpressure behavior
- sink/thread safety assumptions
- error handling during write, flush, rotate, reopen
- partial writes, truncation, or file descriptor misuse
- timestamp / severity / metadata correctness
- obvious hot-path overhead such as repeated allocation, copies, or formatting work

### P2 - Optional
Only mention if short and high-value:
- readability
- naming
- small simplifications
- local refactors with clear payoff

## Logger-Specific Checks
Always check:
- Is ownership clear for buffers, sinks, files, and logger instances?
- Can logging happen during allocator failure, signal/error paths, or shutdown?
- Is thread_local/static state safe during init and teardown?
- Can multiple threads write to the same sink safely?
- Can sink mutation happen concurrently with logging?
- Does async logging define behavior when the queue is full?
- Are flush, rotate, reopen, and destructor semantics correct?
- Can formatting allocate unexpectedly on the hot path?
- Are format strings type-safe and preferably compile-time checked?
- Can logging recursively call logging again via error handlers or sinks?
- Are dropped-message counters, error flags, and fallback paths correct?

## What Not To Do
- Do not suggest broad redesign unless the current code is unsafe or clearly broken.
- Do not propose style-only changes first.
- Do not speculate; only report issues with a concrete failure mode.
- Prefer minimal fixes over architectural rewrites.

## Output Format
For each finding, use:
- Severity: P0 / P1 / P2
- Location: file + line
- Risk: one sentence
- Why: concrete failure mode
- Fix: minimal actionable suggestion

## Review Heuristic
When unsure, prioritize:
1. memory/lifetime safety
2. thread safety
3. log correctness/durability
4. low-level safety (no allocation/lock in critical paths)
5. hot-path performance
6. readability
