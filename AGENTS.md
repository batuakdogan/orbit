# Working on ORBIT

## Phase boundary

Phase 7 adds [bounded recovery](docs/fault-tolerance.md) to [local worker execution](docs/native-worker-runtime.md) alongside
[trace-driven scheduling](docs/orbital-scheduling.md) and the
[synthetic experiment](docs/scheduling-experiment.md). Start Phase 8 only when explicitly
requested. Avoid empty modules, placeholder APIs, fabricated outputs and unrelated
infrastructure. Licensing is pending.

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
clang-format --dry-run --Werror apps/orbit/*.cpp apps/orbit/*.hpp \
  core/include/orbit/*.hpp core/include/orbit/sim/*.hpp \
  core/src/*.hpp core/src/*.cpp native/*.hpp native/*.cpp tests/*.cpp
ruff format --check orbital
ruff check orbital
```

Use the same CMake sequence with `release` and `ubsan` for build changes. Use `sanitize`
on supported toolchains. See the [README](README.md) for the Apple Clang 17 limitation,
optional clang-tidy and clean build instructions. Report checks actually run and any
remaining platform gaps.
