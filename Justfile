# Otium development commands. Builds live in build/<machine>-<os>/, one Meson
# configuration per subdirectory, so a checkout synced between machines keeps a
# build for each. See docs/language-guide.md.

set positional-arguments

export PYTHONPATH := justfile_directory() / "tools" + ":" + justfile_directory()

builds := justfile_directory() / "build" / `echo "$(uname -m)-$(uname -s | tr A-Z a-z)"`
export OTIUM_BUILD := env("OTIUM_BUILD", builds / "default")

# Configure and build the C runtime and native helpers
build:
    @test -d "$OTIUM_BUILD/meson-info" || meson setup "$OTIUM_BUILD"
    meson compile -C "$OTIUM_BUILD"

# Run tests; pass suite names (lang, c, native, gpu, bench) or test names
test *args: build
    tools/meson-test default "$@"

# Tests with the optimizer switched off, then each of its components in turn. Run before merging optimizer work
test-opt *args: build
    #!/bin/sh
    set -eu
    for opt in none -direct -transform:list -transform:append -transform:equal -inline -inline-core -types -records; do
        echo "== OTIUM_OPT=$opt"
        if [ "$opt" = none ]; then boot="$OTIUM_BUILD/otium-noopt.boot"; else boot="$OTIUM_BUILD/otium.boot"; fi
        OTIUM_OPT=$opt OTIUM_BOOT=$boot tools/meson-test default "${@:-lang}"
    done
    echo "== OTIUM_OPT_CHECK=1"
    OTIUM_OPT_CHECK=1 tools/meson-test default "${@:-lang}"
    echo "== OTIUM_OPT_INLINE_BUDGET=0"
    OTIUM_OPT_INLINE_BUDGET=0 tools/meson-test default "${@:-lang}"

# Run N generated programs on the VM and natively, from seed FIRST, and report the first that differs
fuzz-compiler n="100" first="1": build
    tools/fuzz-compiler {{n}} {{first}}

# Tests on the VM instead of native code
test-vm *args: build
    tools/meson-test vm "$@"

# C runtime tests under ASan/UBSan with object kind checks, built in the asan configuration
sanitize *args:
    @test -d "{{builds}}/asan/meson-info" || meson setup "{{builds}}/asan" -Db_sanitize=address,undefined -Druntime_checks=kinds -Dui=disabled
    meson compile -C "{{builds}}/asan"
    ASAN_OPTIONS=detect_leaks=0 meson test -C "{{builds}}/asan" --suite c --print-errorlogs "$@"

# C runtime tests with every collection moving objects into fresh memory, so a missed root faults
check-roots *args:
    @test -d "{{builds}}/roots/meson-info" || meson setup "{{builds}}/roots" -Db_sanitize=address,undefined -Druntime_checks=roots -Dui=disabled
    meson compile -C "{{builds}}/roots"
    ASAN_OPTIONS=detect_leaks=0 meson test -C "{{builds}}/roots" --suite c --print-errorlogs "$@"

# Run every test, including native, GPU and benchmark ports
test-all: build
    meson test -C "$OTIUM_BUILD" --setup all --print-errorlogs

# Install the commit hook (repository-wide setting)
setup:
    git config core.hooksPath tools/hooks

# Format Otium source in place, or list changes with --check
fmt *args:
    @if [ "$#" -eq 0 ]; then set -- lib examples benchmarks manse llm agent tui; elif [ "$#" -eq 1 ] && [ "$1" = --check ]; then set -- --check lib examples benchmarks manse llm agent tui; fi; ./otium fmt "$@"

lint *args:
    @if [ "$#" -eq 0 ]; then set -- lib examples benchmarks manse llm agent tui; fi; OTIUM_PATH="{{justfile_directory()}}${OTIUM_PATH:+:$OTIUM_PATH}" ./otium lint "$@"

# Find definitions that nothing in the libraries and programs uses
unused *args:
    @./otium unused {{args}} --api lib --api llm --api tui manse agent tests/agent

# Format C sources with clang-format, or check with --check
format-c *args:
    c/tools/format-c {{args}}

# Check documentation locations and the paths they name
check-docs:
    tools/check-docs

# Count source lines with cloc; use --help for scopes and exclusions
loc *args:
    @python3 tools/loc "$@"

# Check the C runtime for errors and text building that skip the shared helpers
c-lint *args:
    c/tools/c-lint {{args}}

# Refresh the checked-in boot file VM builds start from (c/otium-vm.boot)
vm-seed: build
    cp "$OTIUM_BUILD/otium-vm.boot" c/otium-vm.boot
    meson compile -C "$OTIUM_BUILD"

# Managed-pointer analysis of the C runtime; needs LLVM development tools
gc-lint *args:
    c/tools/gc-lint/run {{args}}

# Regenerate LLM-written docs from their .md.spec files; pass docs to pick some
docs *args:
    tools/generate-docs "$@"

# Regenerate checked-in launcher catalogs, runtime reference tables and docs/reference.json
generate:
    python3 tools/generate-cli.py
    python3 tools/generate-reference.py
    python3 tools/generate-diagnostics.py
    ./otium tools/export-reference.ot

# Regenerate the local SDL ABI manifest from the installed headers
sdl-manifest *args:
    python3 native/sdl/setup.py {{args}}

# Wall-clock benchmarks; see benchmarks/README.md
bench *args: build
    python3 benchmarks/run.py {{args}}

# C runtime microbenchmarks; pass a workload name to run one
bench-c *args: build
    meson compile -C "$OTIUM_BUILD" c/bench-runtime ffi-fixture-17.so
    "$OTIUM_BUILD/c/bench-runtime" {{args}}

# Remove this machine's builds
clean:
    rm -rf "{{builds}}"
