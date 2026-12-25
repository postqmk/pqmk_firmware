# Onekey on MCS-51

This is a compiler and simulator target for the 8051 instruction set.
It runs PQMK's main loop, direct-pin matrix scanner, debounce, action and
keymap processing, and host report generation. Use it to test the port.
**Do not flash this image to a keyboard.**

## Build and test

Install SDCC 4.6.0 with the MCS-51 libraries and assembler, GNU Make 4.3
or newer, Python 3 and the usual PQMK CLI dependencies. The smoke test
also needs uCsim's `s51` executable. From the firmware root, run

```sh
pqmk compile -kb handwired/onekey/mcs51 -km default
python3 platforms/mcs51/smoke.py
python3 -m unittest discover -s platforms/mcs51
```

The build produces `handwired_onekey_mcs51_default.hex` (Intel HEX) and
leaves the linker map and memory summary in `.build/` as `.map` and `.mem`.
It uses SDCC's large memory model with automatic variables on the internal
stack. The simulated 8052 has 256 bytes of internal RAM and separate XRAM
and code spaces. The linker reports available stack space, not peak use.

## Simulation

Pin numbers 0 through 7 select bits of port 1. The default key is an
active-low switch on P1.1. The smoke test checks the Onekey startup hook,
then drives the pin and checks that the eight bytes at `mcs51_report` in
XRAM go from idle to `KC_A` and back to idle.

Each pass through the main loop advances a synthetic clock by one
millisecond. Settings use transient EEPROM. A hardware port will need
the chip's pin mapping, timer, host transport and reset implementation.
The simulated host records only 6KRO keyboard reports.

## Compiler support

The platform supports the PQMK fork and stock SDCC 4.6.0. In a workspace
with sibling `sdcc` and `pqmk-8051` checkouts, run these commands from
the firmware checkout to build and use the fork.

```sh
../sdcc/support/scripts/build-mcs51.sh
export PATH="$(cd ../sdcc-local/bin && pwd):$PATH"
sdcc --version
python3 ../sdcc/support/regression/mcs51-program/test_program.py
```

The version contains `/pqmk` when the fork is active. Put the matching
compiler, assembler and linker first on PATH together. The fork uses
the C parser to index definitions in `.idx` files, then selects the weak
definitions to omit per translation unit in `.omit` files. The compiler
itself performs collection and assembly optimization. The assembler
and linker supply transfer records for page relaxation. None of the
Python build filters run in this mode. Use `-e SDCC_NATIVE=yes` to
require the fork or `-e SDCC_NATIVE=no` to exercise the Python filters.

Both compilers accept short case ranges in C2y mode.
Large ranges use PQMK's range predicates because expanding thousands of
case labels is expensive. Named local variables avoid an SDCC 4.6 issue
when a function directly returns another function's union result.

With stock SDCC, [the resolver](../../../../platforms/mcs51/resolve.py) runs after preprocessing
and before code generation. It keeps strong definitions in preference to
weak defaults, leaving declarations in the other translation units so SDCC
cannot inline a discarded hook. It handles PQMK's function hooks and
brace-initialized lookup tables. It does not implement general weak linkage
for external libraries or undefined weak references.

### Unused functions

The [stock SDCC collector](../../../../platforms/mcs51/collect_sdcc.py) runs
after SDCC has inlined calls and before assembly. It follows references
across the whole project, including function addresses in initializers,
jump vectors and callback tables. Unreachable functions and unused
out-of-line copies of header helpers can then be removed from each
translation unit. The linker still handles the SDCC runtime libraries.

Under `.build/obj_<target>/`, compare `.raw` (compiler output) with
`.asm` (assembler input) and use the relocated `.rst` and `.map` for
simulator addresses. Changing a caller can change another file's `.asm`
even when its `.raw` stays the same.

This pass recognizes SDCC 4.6's ordinary CSEG functions. Startup, data,
interrupt handlers and naked functions are retained. For an entry point
known only to an external library or called by numeric address, add its
C name to `SDCC_KEEP` in `rules.mk`, for example `SDCC_KEEP += board_hook`.
To compare against an unfiltered build, pass `-e SDCC_GC=no` to
`pqmk compile`. Rebuild without the override to restore the default.

### Assembly optimizations

SH68F90 enables the passes below with SDCC 4.6 and the collector enabled.
The native fork (since pqmk2) adds `compact`. Stock SDCC uses the
[Python optimizer](../../../../platforms/mcs51/optimize_sdcc.py) for the
other four passes. Other targets can opt in with `SDCC_ASM_PASSES` in
`rules.mk`.

| Pass | Effect |
| --- | --- |
| `empty` | Remove direct calls to single-RET functions and fold tail jumps to them. Function pointers remain valid. |
| `step` | Reuse DPTR or increment it for adjacent offsets within a basic block. |
| `compact` | Forward calls through wrappers, fold local branches and share repeated sequences in bank-zero functions using the internal stack. |
| `tails` | Replace duplicate function endings with a jump to one shared copy. This can add a jump on the return path. |
| `page` | Use ACALL and AJMP where a preliminary link puts both addresses on the same 2 KiB page. |

With pqmk3, SH68F90 defaults to `SDCC_OPT=speed`. This passes
`--opt-code-speed` to compilation and whole-program optimization.
It keeps short loops inline and requires at least five bytes of code
before considering a shared helper. To prioritize flash, use
`-e SDCC_OPT=size` with `pqmk compile`. Size mode considers sequences
from four bytes, including loop bodies. Both policies keep the same
features and apply the same stack safety checks. Other targets and
older toolchains retain their size default. The native policy flag
is passed to the whole-program driver only with pqmk3.

Sharing code with `compact` adds calls and can use up to four extra stack
bytes at a call site. Check interrupt headroom and timing. To use the
previous pass set, build with `-e SDCC_ASM_PASSES=empty,step,tails,page`.

The [stock SDCC page pass](../../../../platforms/mcs51/relax_sdcc.py) recalculates
addresses as the code shrinks and verifies destinations after the final
link. The preliminary `.wide.asm` and `.wide.rst` listings and `wide.hex`
inside the object directory are for layout only. Use the final target HEX
and matching listings for simulation. The final link enforces the board's
flash limit.

To select a subset, pass `-e SDCC_ASM_PASSES=empty,step` to `pqmk compile`.
Use `-e SDCC_ASM_PASSES=no` to keep only collection. Setting `SDCC_GC=no`
disables both collection and these passes. Entries in `SDCC_KEEP` are
also excluded from assembly rewrites.
