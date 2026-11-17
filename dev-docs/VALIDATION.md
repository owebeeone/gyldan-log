# Validation

## Native database integration

17 November 2026. The settled mutex-based routing and native append integration
passed the focused GCI matrix in Debug and Release on all seven profiles:
Windows 11/MSVC 19.44, Windows 10/MSVC 19.33, macOS ARM64/Apple Clang 21,
macOS x86-64 through Rosetta/Apple Clang 21, WSL/GCC 14.3, WSL/Clang 18.1,
and Raspberry Pi ARM64/GCC 14.2. Rosetta is emulation, not native Intel hardware.

The common 738-file source snapshot is `7b07fa62be6e`; the complete report is
`~/.gci/runs/20261117-234056-4291brvd/summary.json`, with individual worker logs.
Each configuration ran six focused CTest checks and installed its packages.
The `logging-debug` / `logging-release` presets select these checks explicitly;
they do not claim a rerun of the complete Shared or provider suites everywhere.

Coverage includes producer-side context, lazy disabled arguments, category
thresholds, default/custom directory creation, full root-journal filename plus
`.log`, append preservation across re-enabling, retained route updates,
database output separation, process/database/handle fields, native file
instrumentation, Catalog discovery with `logs` present, and destination errors.
A substituted short native write is attempted once, retained as a reporter
failure with byte-count evidence, and never retried as another append.
Four concurrent native processes append 800 records of more than 8 KiB to one
file; the test checks complete bodies, unique producer/ordinal pairs and counts.
The other four checks audit source rules in Shared, Files, Mapped and Log.

Local MSVC Debug also passed all **30 Log checks** and **69 Files checks**,
including independent header compilation and installed/subdirectory consumers.
The Log checks exercise re-entry into route configuration from a producer
description, proving it runs after the route mutex is released. Local Shared
logging, native factory and seal-executor tests passed, as did its source rules
and both consumer modes. The installed consumer needed the test-only GoogleTest
libraries built first; this was a local partial-build prerequisite.

A broader `shared.native_open` regression did not pass during this work. Its
sandbox run failed while changing permissions on a missing fixture segment;
an unsandboxed run later reported `activation selected an unexpected working-set
action` in the `interrupt final replacement activation` phase. No baseline
comparison established the cause. This is recorded as an unresolved broader
recovery-test result, not silently counted as passing or used to expand the
logging change into recovery work. Native recovery behavior was not changed;
the only non-logging adjustment there makes existing map-key integer conversions
explicit for the older MSVC warning policy.

The routing uses an ordinary mutex to retain or replace a destination
`shared_ptr`, then releases the mutex before enablement checks, producer
callbacks, submission or final destination destruction. This avoids the Apple
library's missing atomic-shared-pointer specialization and the older atomic
free-function deprecation diagnostics. No extra file locking is used for
native append, and no power-loss durability or performance claim is made.

Python native bindings and pre-root-selection diagnostic routing remain outside
this implementation. The sections below describe earlier logger-only snapshots.

## Lazy context binding

Validated 17 November 2026: all seven profiles in the table below passed Debug
and Release with the new binding, each running all 28 CTest checks. WSL Clang's
AddressSanitizer/UndefinedBehaviorSanitizer preset also passed all 28 checks.
Header self-compilation, source rules and both consumer modes passed.

Configuration accepts the valid disabled-call fixture and rejects six invalid
contracts, including an unpaired field inside an object-provided context lambda
even when the logging statement's build mask is false.

New runtime cases cover disabled callback/argument suppression, producer-only
description, captured fields surviving mutation and destruction of their owner,
source-location forwarding, description failure without partial publication,
cross-context duplicate names, copyable owning handle facades, composed context
callbacks, null-owner refusal, closed-runtime suppression, worker-side value
rendering and concurrent producers sharing a bound logger.

GCI runs in the controller's `~/.gci/runs/`:

- Matrix: `20261117-224114-fol8a9e4`.
- Sanitizers: `20261117-224307-_o7trnyr`.
- Both used source snapshot `a7b444d53384`. At that binding checkpoint, the nine
  production headers totaled 1,000 nonblank lines, including comments, and no
  other subsystem's implementation had been modified.

## Initial pipeline baseline

Validated 17 November 2026. Local MSVC 19.44 Debug passed all 19 CTest checks.
The build also independently compiled every public header. CTest includes source
rules and installed-package/add_subdirectory consumers.

GCI ran the same source snapshot on seven compiler/platform profiles. Every
profile passed Debug and Release, each with all 19 CTest checks, independent
header compilation, consumer builds, install and the configure-time compilation
contracts below.

| Profile | Compiler | Debug | Release |
| --- | --- | --- | --- |
| Windows 11 x86-64 | MSVC 19.44 | Passed | Passed |
| Windows 10 x86-64 | MSVC 19.33 | Passed | Passed |
| macOS ARM64 | Apple Clang 21 | Passed | Passed |
| macOS x86-64 on the ARM Mac via Rosetta | Apple Clang 21 | Passed | Passed |
| WSL x86-64 | GCC 14.3 | Passed | Passed |
| WSL x86-64 | Clang 18.1 | Passed | Passed |
| Raspberry Pi ARM64 | GCC 14.2 | Passed | Passed |

An additional GCI run of the sanitize preset on WSL Clang passed all 19 checks
with AddressSanitizer and UndefinedBehaviorSanitizer. These are not ThreadSanitizer
results.

GCI reports are in the controller's `~/.gci/runs/` directories:

- Matrix: `20261117-205819-kapj971s`.
- Sanitizers: `20261117-210153-y521zg9p`.
- Both captured source snapshot `650538d20e02` before the final validation-doc
  update; production source is unchanged.

Configuration also compiled a valid disabled logging call and rejected five
invalid contracts: unpaired fields, a non-string field name, unsupported
capture, a missing renderer and runtime-selected severity. Diagnostics were
checked so unrelated build failures do not qualify as expected rejection.

Runtime coverage includes both gates, all named severities and general form,
call-site source metadata, shared category configuration, background ownership
after producer mutation/destruction, deferred rendering, explicit immutable
retention/release, four concurrent producers, bounded overflow, expression and
capture failures, continued delivery after rendering failure, reporter fanout,
flush errors, duplicate-name refusal, shutdown/retained handles, JSON escaping
and stream failure.

An optimized GCC 14 assembly probe of the valid build-disabled fixture reduced
the logging function to return, with the platform's control-flow entry marker.
No event/value text or logging work remained. This establishes elimination for
that GCC configuration, not an all-compilers code-generation guarantee.

Acceptance decision: the project owner accepts the optimized GCC probe as
sufficient evidence of build-disabled code elimination. Repeating assembly
inspection for every supported compiler is not a requirement. Runtime-disabled
logging retains its enablement check and skips payload evaluation.

At the initial checkpoint, seven production headers totaled 824 nonblank lines,
including comments.
There is no integration-level global or instrumentation change in another
Gyldan subsystem. No performance or power-off durability claim is made; this is
an in-memory diagnostic pipeline.
