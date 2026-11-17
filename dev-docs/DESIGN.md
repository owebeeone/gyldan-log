# Structured logging design

The component implements the API established in the usage sketch: one named
event, alternating name/value arguments, constant severity, and automatic
category/time/thread/source metadata. It is header-only C++23, with no runtime
dependencies beyond the standard library and threads.

## Boundaries

| Part | Responsibility |
| --- | --- |
| Macros | Constant severity and build guard, runtime guard, call-site source location, payload exception boundary. |
| `Capture<T>` | Produce an owned snapshot and report its accounted payload size. |
| `Render<T>` | Append a captured value's textual representation on the delivery thread. |
| `Logger<Build, Reporter>` | Cached category handle, atomic threshold access, submission. |
| `Runtime<Build, Reporter>` | Category registry, queue, delivery serialization, worker lifecycle and failure evidence. |
| `Reporter<Sink, Formatter>` | Render an event to a complete output record and deliver it through the supplied sink. |
| `FanoutReporter` | Attempt every reporter, retaining failure after the other reporters have been attempted. |
| `Channel` / `Destination` | Reconfigurable integration route; retain a destination copy under a mutex, then release the lock before producer callbacks and submission. |

`gyldan_log.h` is the umbrella. Individual headers separate vocabulary, capture,
reporters, runtime and macros. The heterogeneous owned record has a named
type-erasure boundary in `detail/record.h`; capture and rendering remain typed.
`RecordBuilder` uses owned typed field batches for incremental context enrichment.

The library has no global, implicit current context or thread-local logging
context. Gyldan integration supplies database/handle-bound logger objects through
the existing first macro argument. Applications can retain these in context
objects. A global integration registry may manage configurations but must not
select a mutable current database for logging. Files and Shared supply their
integration outside this standalone component.

Integration decision: a handle or other logged object supplies a lazy
description lambda. Its bound logger pins the stable owner state; the lambda's
back-reference is non-owning. Invoke it only on the producer, after both guards
pass, to append named fields to the owned record. Queued records do not execute
the lambda or inspect the object on the delivery thread. `with_context` and
`RecordBuilder` implement this binding. The object supplies `log_context()`;
obtaining that callback happens once at binding, while description happens
only during producer-side submission. An explicit owner-pin/callback overload
and support for copyable owning handle facades are provided too.

Callbacks are stored by concrete type without std::function. Each `entry.add`
captures an owned typed field batch. This optional path allocates batches and a
final record and validates names across them; it is not claimed to be faster
than direct fixed-tuple submission. Concurrent producers may invoke the same
const callback concurrently, so object reads must be thread-safe. Callbacks
must not retain the builder or perform logging lifecycle operations.

### Python integration decision

The Python-facing integration will configure native plain-text file output for
a selected database. The default directory is `logs` inside the shared-files
directory, and the filename is the full root journal filename plus `.log`.
A second enabling form takes a destination directory; either form creates its
directory if needed. Output uses native atomic append, with a producer process
ID per entry and one native write per complete rendered record. Additional
cross-process locking is not prescribed; short writes must be detected and
reported, and remainder retries cannot promise record atomicity. The native
integration owns the file and its
background reporter; Python supplies configuration rather than a file object,
descriptor, callback or event-consumption task.

See [database-scoped integration](GYLDAN_INTEGRATION.md) for the proposed Python
controls, automatic database/handle fields, existing context seams, opening
diagnostics and lifecycle rules. Native output, the initial Files/Mapped/Shared
instrumentation and the separate Shared Python logging plugin are implemented.
The native Python Core model-handle binding remains separate work.

## Gates and compilation

The general macro initializes a local `constexpr Level`; its named variants
forward fixed severities. A nonconstant severity fails compilation. The build
policy supplies a constant `LevelSet`, checked by an ordinary `if`, followed by
the category's atomic runtime threshold. Disabled payloads remain fully subject
to capture/render constraints. There are no preprocessor conditionals or
build-disabled `if constexpr` bodies.

The logger expression is evaluated once after the build guard; callers should
use a cached handle. Event/field expressions are evaluated only after both
guards and inside a catch boundary. Expressions used to obtain the logger itself
remain application code and must not throw. Field-expression order follows
ordinary C++ argument evaluation rules; logging arguments must not perform
business-critical mutations.

Source location is captured in the macro expansion at the application call site.
Category identity comes from the handle. Each statement's field count, name
types, capture policy and renderer are checked even if its build mask is false.
Configuration has a valid compile-contract fixture plus independently rejected
bad cases so an unrelated include/link failure cannot count as validation.

## Owned records and deferred work

An enabled call snapshots its arguments into an ordinary, properly constructed
C++ tuple. Arithmetic and enum values are copied; borrowed strings and byte
spans copy their contents. String temporaries can move. Event and field names
are also copied safely in this first version. Duplicate or empty names fail
capture without submitting a partial record. Standard string/string-view inputs
preserve embedded NULs; raw character pointers/arrays use C-string semantics.

These are in-memory typed binary values, not preformatted messages and not a
portable binary log-file format. The queue owns the complete record. Destroying
it runs the correct destructors, including retained shared owners. There is no
raw memcpy of strings, shared pointers or arbitrary application objects.

Application specializations provide `Capture<T>::stored_type`, `take(value)` and
`bytes(stored)`, plus `Render<stored_type>::append(string, value)`. A snapshot
must own or safely retain its contents and have nonthrowing destruction. Its
size policy runs on the producer once and may throw into the capture boundary.
Rendering must be valid for the captured type and may throw into the delivery
boundary. Strong IDs can capture their numeric representation and reuse its
renderer. Arbitrary pointers, shared pointers and user objects have no guessed
deep-copy policy. In particular, an error code with a borrowed custom category
needs an application-owned capture policy.

`Immutable<T>` explicitly retains `shared_ptr<const T>` when the caller promises
immutability through every alias and safe worker-thread reads. Constness alone
does not make that promise. Its underlying data is released after delivery or
queue disposal. No retained-owner work happens for a disabled statement.

## Delivery and synchronization

Settings choose synchronous delivery or one background worker. The default is
background delivery with a 256 KiB accounted-byte queue and `drop_and_count`.
The queue uses a mutex/condition variable and standard containers; it is not a
lock-free or allocation-free logger. A too-large record or a full queue is
dropped and counted without waiting for queue space. Capture and submission
still allocate and acquire locks when enabled.

Queue charging includes record objects and the owned name/value sizes reported
by capture policies. It excludes allocator overhead, reserved string capacity,
the record currently being delivered, category registry, formatting output and
shared payload allocations owned elsewhere. Thus it bounds accounted queued
storage, not total memory. A producer constructs a record before admission, so
temporary producer-side storage is also outside that bound.

Reporter calls are serialized in both modes. A reporter sees views valid only
for the duration of `report`; a reporter that retains data must copy it. Text
and JSON formatters escape control characters. JSON application fields are
rendered strings in a separate `fields` object; this version does not preserve
JSON numeric types. Text names and values are expected to be UTF-8; arbitrary
bytes should be logged through a byte span, which renders as hexadecimal.

Runtime category registration/control is mutex protected; thresholds and
counters are atomic. A threshold change affects subsequent checks and does not
retract records already admitted. Queue order is admission order; timestamps
are observations, not a cross-thread causality guarantee. Pass operation and
transaction identifiers explicitly as fields for correlation.

## Failure and shutdown

Payload expressions/capture/submission, rendering, reporting and flush failures
do not escape logging macros or worker delivery. They increment `failed` and
retain the latest exception, stage and source through `last_failure()`. Queue
loss has a separate `dropped` count. Failure evidence is not recursively logged.
Control/setup APIs may throw for allocation or invalid configuration.

Join producers, call `stop_and_drain`, then release sink resources. Shutdown
closes admission under the queue mutex, drains accepted records, joins the worker
and flushes reporters. It is idempotent; the runtime destructor also invokes it.
Logger handles may outlive the runtime object and become disabled after closure.
Sinks may block, so draining shutdown has no hard deadline. Reporters must not
recursively log to, stop or destroy their own runtime. Sink state must not be
modified externally while a reporter uses it unless the sink synchronizes that
access. Separate runtimes sharing one sink must supply their own sink-level
synchronization.

OS-specific operations remain in gyldan-files or application-provided bindings.
`StreamSink` uses only standard streams and supplies no filesystem, mmap,
locking, signal handling or durability policy.
