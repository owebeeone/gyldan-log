# Logging API: usage sketch

Status: the first implementation follows this calling interface. The examples
remain illustrative: application types and operations such as `WorkerId`,
`FileId` and `inspect_mapping` require the application's definitions and capture
policies. A complete standalone example is in the README.

The starting point is Austria's guarded, structured event model, expressed with
C++23-era facilities and variadic named fields instead of stream insertion.
Calling sites use a macro so that developers do not have to write, repeat or
remember the enablement guards. Named fields are passed as alternating name,
value arguments, without a wrapper around each pair.

## Behaviour the examples are intended to express

- An event has a stable name or description and named, typed values. Callers do
  not build a free-form message or supply a message-format string.
- Every event has a category and severity. Build-time configuration limits the
  available levels; thread-safe runtime configuration selects within that set.
- The severity of a logging statement is a compile-time constant, whether it is
  part of the macro name or supplied explicitly to the general macro. Runtime
  settings control enablement, not the statement's severity.
- A call-site macro places an ordinary constant build-mask guard before the
  runtime category guard. Disabled events evaluate no field expressions,
  construct no payload and copy no values.
- All logging expressions remain type-checked in every build. Guards are
  ordinary `if` statements, including when their result is constant. No
  `#if` exclusion or discarded template branch hides the calling code. A macro
  that expands into ordinary C++ guards is permitted and required here.
- Enabled asynchronous events capture an owned snapshot before returning.
  Formatting and output happen on the logging worker.
- Source location is captured at the user call site. Timestamp, thread identity,
  category and severity are automatic metadata. Operation and transaction
  identities are named fields in this sketch.
- One application-owned runtime serves multiple threads. A cached category
  logger is a copyable handle to that runtime, rather than a separate worker.

## 1. Application setup

```cpp
#include "gyldan_log.h"
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace gl = gyldan::log;

struct BuildLogging {
    static constexpr auto enabled_levels = gl::LevelSet::all();
};

int main() {
    gl::Runtime<BuildLogging> logging{
        gl::Settings{
            .default_threshold = gl::Level::warning,
            .delivery = gl::Delivery::background,
            .queue_capacity = gl::QueueBytes{256 * 1024},
            .when_full = gl::WhenFull::drop_and_count
        },
        gl::TextReporter{gl::StreamSink{std::cerr}}
    };

    auto mapped = logging.logger("mapped");
    auto journal = logging.logger("journal");

    mapped.set_threshold(gl::Level::debug);
    journal.set_threshold(gl::Level::info);

    // Start and join application workers here; see the next example.

    logging.stop_and_drain();
}
```

The settings and reporter above are examples. The threshold includes that
severity and more severe events. Levels, from most
detailed to most severe, are `trace`, `debug`, `info`, `warning`, `error`,
`critical`; `off` disables the category at runtime.

Setup creates categories and their stable handles. The hot path does not search
for a logger by name. The runtime owns queue and worker lifetime. Sink bindings
must outlive its draining shutdown. File output would be another supplied sink;
OS-specific operations remain in gyldan-files.

## 2. Two application threads sharing one category logger

This replaces the worker comment in the setup example:

```cpp
auto work = [mapped](WorkerId worker) {
    std::string filename = choose_segment_filename(worker);
    FileId file = identify_file(filename);
    AccessMode access = AccessMode::read_only;

    GYLDAN_LOG_DEBUG(mapped, "file.sync_requested",
        "worker", worker,
        "file", file,
        "filename", std::string_view{filename},
        "access", access,
        "sealed", true,
        "mapping", inspect_mapping(file)
    );

    // The logging call has captured the filename if the event was accepted.
    // The logging worker never borrows this local string's storage.
    filename.clear();
};

std::jthread first{work, WorkerId{1}};
std::jthread second{work, WorkerId{2}};

first.join();
second.join();

// Both producers have stopped before the setup example drains the logger.
```

The macro introduces both guards. `inspect_mapping(file)` and every other field
expression occur inside those guards after expansion. An ordinary logging
function that checks enablement after receiving its arguments would not satisfy
this requirement.

The enabled path captures the supplied values and submits one complete record.
Names in these examples are literals. This first implementation captures names
into owned storage along with the values; static-name interning is a possible
later optimization. There is no public event
gate, extra submission step or destructor-triggered emission at the calling site.

The variadic interface must reject an unpaired name or value, a name position
with an unsupported string type, or a value without capture and rendering
support. These checks apply even when the event is disabled. String-type
validation alone does not establish a name's lifetime: the examples use literal
names, and any future support for runtime names must capture them safely.

### Intended expansion shape

This is explanatory pseudocode, not a macro definition or an implementation:

```cpp
do {
    constexpr auto gyldan_log_detail_level_ = gl::Level::debug;
    constexpr bool gyldan_log_detail_built_ =
        /* logger type's build mask permits gyldan_log_detail_level_ */;
    if (gyldan_log_detail_built_) {
        auto&& gyldan_log_detail_logger_ = (mapped);
        if (gyldan_log_detail_logger_.enabled(gyldan_log_detail_level_)) {
            gyldan_log_detail_logger_.submit(
                gyldan_log_detail_level_,
                std::source_location::current(),
                "file.sync_requested",
                "file", file,
                "mapping", inspect_mapping(file)
            );
        }
    }
} while (false);
```

The build mask is obtained from the logger's type without evaluating the logger
expression. That expression is then evaluated once, inside the build guard.
The constant build decision and the runtime decision remain separate. Both
bodies must still be type-checked, including capture and rendering requirements.
The compiler may eliminate a build-disabled site through constant folding;
absence of emitted instructions must be verified on the supported compilers.

Macro temporaries use the long `gyldan_log_detail_` prefix inside the local
`do` block to reduce clashes with application names. This reduces collision
risk; it does not make a C++ macro fully hygienic. Avoid reserved identifier
spellings, including names containing a double underscore.

`std::source_location::current()` appears inside the macro expansion after both
guards. It captures the application's macro invocation, not a library helper's
definition. Its file, line and function travel with the queued record. The
category comes from the selected logger, rather than inferred module metadata.

## 3. Different severities, with structured evidence

```cpp
GYLDAN_LOG_TRACE(mapped, "mapping.lookup_started",
    "file", file,
    "offset", offset
);

GYLDAN_LOG_INFO(journal, "journal.commit_acknowledged",
    "transaction", transaction,
    "generation", generation
);

GYLDAN_LOG_WARNING(mapped, "segment.seal_retry_scheduled",
    "file", file,
    "attempt", attempt,
    "reason", reason
);

GYLDAN_LOG_ERROR(mapped, "file.sync_failed",
    "file", file,
    "access", access,
    "sealed", sealed,
    "phase", phase,
    "os_error", os_error
);
```

`GYLDAN_LOG_CRITICAL` follows the same syntax. No shifts, concatenation or
preformatted error messages are required. A type's rendering policy decides how
values such as `FileId` or `AccessMode` appear. A missing capture or rendering
policy must be a compilation error, even when the event's severity is disabled.

## 4. General macro with an explicit, constant severity

The general form takes severity as an argument rather than in its name:

```cpp
GYLDAN_LOG(mapped, gl::Level::warning, "segment.seal_retry_scheduled",
    "file", file,
    "attempt", attempt,
    "reason", reason
);

constexpr auto failure_level = gl::Level::error;

GYLDAN_LOG(mapped, failure_level, "file.sync_failed",
    "file", file,
    "access", access,
    "os_error", os_error
);
```

`GYLDAN_LOG_ERROR(logger, event, ...)` is the convenience spelling of
`GYLDAN_LOG(logger, gl::Level::error, event, ...)`. All named severity macros
delegate to the same general mechanism.

The general macro requires its level argument to initialize a `constexpr`
severity inside the expansion. An enum constant, a `constexpr` variable or an
appropriate non-type template parameter can supply it. A runtime-selected level
is a compilation error. This keeps the build-mask test constant, just as for
the named macros, while the runtime category check remains dynamic.

The local variables use `constexpr`, which already requires their initializers
to be constant expressions. `consteval` applies to functions, not variables.
A helper for validating severity or querying the build mask could be a
`consteval` function, but one is not required to enforce these local constant
initializations. This choice does not change the ordinary `if` guards or the
requirement to type-check their bodies.

The expansion still uses ordinary `if` statements; neither form hides disabled
field validation behind `#if` or `if constexpr`. Source location and payload
capture occur only after both guards pass.

## 5. Runtime selection and build-time limits

```cpp
// Safe while other threads use the cached mapped handle.
mapped.set_threshold(gl::Level::trace);

// Later, reduce that category's output without changing journal's setting.
mapped.set_threshold(gl::Level::warning);

// Disable that category completely at runtime.
mapped.set_threshold(gl::Level::off);
```

Each enablement check observes a thread-safe category setting. A change affects
subsequent checks; it does not retract records already admitted or queued. An
event admitted just before a level change can still be emitted afterward.

A different build could select the following policy:

```cpp
struct BuildLogging {
    static constexpr auto enabled_levels = gl::LevelSet::of(
        gl::Level::info,
        gl::Level::warning,
        gl::Level::error,
        gl::Level::critical
    );
};
```

The debug and trace calls above keep the same calling syntax and must still
instantiate their field validation. Their constant build guards are false in
that build; an optimizing compiler can eliminate their execution. Raising a
runtime threshold cannot enable a level excluded by the build policy.

## Capture and delivery rules to preserve

| Value supplied inside the gate | Required treatment |
| --- | --- |
| Integers, floating-point values and enums | Capture the value before returning. |
| Borrowed string, const string reference, string view or byte span | Copy the referenced contents; retain no borrowed payload storage. |
| Compound application value | Use an explicit capture policy that owns the required snapshot. |
| Shared owner of immutable data | May retain ownership when immutability through every alias is guaranteed. An ordinary shared pointer does not establish that guarantee. |
| Event and field names | Capture owned text in this first version; never infer static lifetime merely from a const or array type. |

Moving an owned temporary is a possible optimization. Any owning C++ objects
retained in a queue need proper construction and destruction; a byte copy of a
string or shared pointer is insufficient. Use `Immutable<T>` to explicitly
retain a shared owner when the caller guarantees immutability through all
aliases. Ordinary shared pointers require an explicit capture policy.

Background delivery does not make capture free. Enabled calls still evaluate
their field expressions and capture their results. Queue overflow handling and
diagnostic failure reporting must not alter transaction results. The proposed
`drop_and_count` policy records loss rather than blocking ordinary event
submission on queue capacity; it does not promise that shutdown or every
internal operation is wait-free. Inspect `statistics()` for accepted, delivered,
dropped and failed counts; `last_failure()` retains the latest cause, failure
stage and source location.

The worker can render the same event as readable text or structured output.
Automatic metadata and application fields stay distinguishable. The first
version need not offer general-purpose message-format strings.

## Runtime ownership and integration

The library has explicit runtime/logger handles and no global singleton. Gyldan
integration binds a logger to its database destination and logical handle, and
uses that context as the first macro argument. A global integration registry is
possible, but logging must not depend on a mutable global current database.
Passing handles as parameters or in context objects remains supported. See the
[integration proposal](GYLDAN_INTEGRATION.md).

Operation and transaction context are explicit fields in this version. Capture
and rendering are independently specialized policies. Reporter, formatter and
sink are separate collaborators. The initial implementation supports synchronous
delivery and a bounded, dropping background queue; a blocking overflow policy
is not implemented.
