# Working on ORBIT

Start with the [development handoff](docs/development-handoff.md) and check
`git status -sb` and the current commit. The handoff records a verified baseline.
Use the checkout and the current task to resolve later changes.

## Phase boundary

Phase 8A compiles the [portable simulator](docs/webassembly.md) to WebAssembly
and checks parity under Node.js. [Worker recovery](docs/fault-tolerance.md) stays native.
Start Phase 8B only when explicitly requested. Phase 8C is tentative.
Keep browser, visualization and deployment work outside Phase 8A. Avoid empty modules, placeholder
APIs, fabricated outputs and unrelated infrastructure. Licensing is pending.

Read [the architecture](docs/architecture.md) and linked decisions before changing
runtime contracts. Keep deterministic logical time separate from measured worker time.
Only the explicit orbital fetch command accesses CelesTrak. Keep public elements, predicted geometry and
synthetic capabilities distinct. Count success at required ground acceptance.

## Engineering conventions

- Prefer native builds. Keep the two-job default for fanless Apple Silicon laptops.
- Use C++20, target-scoped CMake settings, RAII, explicit ownership, value semantics and
  const-correct interfaces. Avoid owning raw pointers and mutable global state.
- Keep Python dependencies in the root uv environment. Pin dependencies and update
  `uv.lock` deliberately. Keep generated builds, datasets and run output out of Git.
- Document implemented behavior separately from planned work. Add tests for observable
  behavior and failure paths. Update the README and relevant decision records when needed.

## Local checks

Run from the repository root in Bash or Zsh.

```sh
uv sync --locked
source .venv/bin/activate
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
pytest -q
clang-format --dry-run --Werror apps/orbit/*.cpp apps/orbit/*.hpp apps/wasm/*.cpp apps/wasm/*.hpp \
  core/include/orbit/*.hpp core/include/orbit/sim/*.hpp \
  core/src/*.hpp core/src/*.cpp native/*.hpp native/*.cpp tests/*.cpp
ruff format --check orbital
ruff check orbital
```

Use the same CMake sequence with `release` and `ubsan` for build changes. Use `sanitize`
on supported toolchains. See the [README](README.md) for the Apple Clang 17 limitation,
optional clang-tidy and clean build instructions. Report checks actually run and any
remaining platform gaps.

For portable engine, replay or binding changes, run the [WASM checks](docs/development-handoff.md#reproduction-from-the-repository-root)
with the existing SDK. Compare individual task outcomes and journal bytes, keeping
timings separate. Run frozen parity when the original trace is available. Record
missing inputs explicitly. Keep scheduling in C++ and preserve raw 64-bit JSON
tokens across the JS boundary. Reuse build directories and check disk space
before installing tools. Keep at least 8 GiB free on constrained development hosts.
