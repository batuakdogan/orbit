# ORBIT

ORBIT is an independent engineering project to study distributed computation in low Earth
orbit. The planned simulator will compare workload placement decisions under intermittent
connectivity, limited resources and node failures. Its primary outcome will be the time a
required ground station accepts a result.

**Research question.** When a satellite generates a task, how does anticipating future
downlinks affect on-time ground delivery compared with minimizing computation finish time?

**Phase 2 · Deterministic simulation engine.** The C++20 library supports logical time,
ordered events, cancellation, bounded execution and streamed JSON Lines history.
See the [engine guide and example](docs/simulation-engine.md). The CLI still supports
only help and version reporting. Satellite models, orbital traces, workload placement,
worker execution and visualization remain planned.

## Native setup

CI targets macOS ARM64 and Ubuntu x86-64. Linux ARM64 is a portability goal.
Presets use two build jobs to limit sustained CPU load on fanless laptops.
Development requires no Docker installation or background services.

Prerequisites are Git, a C++20 compiler and standard library, and
[uv](https://docs.astral.sh/uv/getting-started/installation/). Use a native ARM64 shell
on Apple Silicon. Initial setup needs network access for the pinned packages, Python if
missing, and the checksum-verified Catch2 source archive for each fresh test build.

### macOS

Install Apple's Command Line Tools if absent, then open a new terminal.

```sh
xcode-select --install
```

### Ubuntu 24.04

```sh
sudo apt-get update
sudo apt-get install -y build-essential git curl ca-certificates
```

### Both platforms

If uv is missing, the following installs the version used by CI in your user account.

```sh
curl -LsSf https://astral.sh/uv/0.11.25/install.sh | sh
export PATH="$HOME/.local/bin:$PATH"
```

From the checkout root, create the isolated environment and activate it.

```sh
uv sync --locked
source .venv/bin/activate
```

[.python-version](.python-version) selects CPython 3.13.10. uv reads
[pyproject.toml](pyproject.toml) and [uv.lock](uv.lock) and supplies CMake, Ninja,
clang-format, Ruff, Pytest and the orbital dependencies. Reactivate the environment in
each new Bash or Zsh session. Re-run the sync after a lockfile change.

## Build and test

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
pytest -q
```

CTest runs Catch2 tests for the engine and CLI, plus a process check of the version string.
Pytest checks the scientific Python libraries without fetching orbital data. Each
runner returns a failure if it collects no tests.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Each preset has its own `build/<preset>/` directory and `compile_commands.json`.
To repeat the build with a fresh directory, select an unused path.

```sh
cmake --preset debug -B build/clean
cmake --build build/clean --parallel 2
ctest --test-dir build/clean --output-on-failure --no-tests=error
```

## CLI

```sh
build/debug/orbit --help
build/debug/orbit --version
```

Both options return 0 and write to standard output. Missing, unknown or additional
arguments return 2 with a usage diagnostic on standard error.

## Quality checks

```sh
clang-format --dry-run --Werror apps/orbit/*.cpp apps/orbit/*.hpp \
  core/include/orbit/sim/*.hpp core/src/*.cpp tests/*.cpp
ruff format --check orbital
ruff check orbital
```

For optional static analysis, use a separate build directory. This invocation analyzes
the CLI and simulation library without downloading or compiling the test framework.

```sh
uv sync --locked --group analysis
cmake --preset debug -B build/analysis -DORBIT_CLANG_TIDY=ON -DBUILD_TESTING=OFF
cmake --build build/analysis --parallel 2
```

### Sanitizers

Apple Clang 17's AddressSanitizer runtime can hang before `main` on recent macOS versions
([LLVM issue 200447](https://github.com/llvm/llvm-project/issues/200447)).
Use the UndefinedBehaviorSanitizer preset on affected machines.

```sh
cmake --preset ubsan
cmake --build --preset ubsan
ctest --preset ubsan
```

Ubuntu CI uses both AddressSanitizer and UndefinedBehaviorSanitizer. On toolchains
with a working ASan runtime the equivalent local commands are

```sh
cmake --preset sanitize
cmake --build --preset sanitize
ctest --preset sanitize
```

## Roadmap

- **0–1** — Architecture decisions, native build and test foundation.
- **2–3** — Deterministic discrete events and an analytical scheduling comparison.
- **4–5** — Offline orbital preprocessing and trace-driven experiments.
- **6–8** — Local workers, recovery and expanded resource models.
- **9–11** — Mission control, scaling studies and release preparation.

See the [architecture and phase gates](docs/architecture.md) for approved design
decisions and the [CI workflow](.github/workflows/ci.yml) for automated checks.
The source licensing decision is pending.
