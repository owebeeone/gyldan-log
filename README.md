# gyldan-log

Header-only C++23 structured logging with owned deferred capture. Production
dependencies are the standard library and threads. There is no library global.

```cpp
#include <gyldan_log.h>
#include <iostream>

namespace gl = gyldan::log;

int main() {
    gl::Runtime logging{
        gl::Settings{.default_threshold = gl::Level::debug},
        gl::TextReporter{gl::StreamSink{std::cerr}}
    };
    auto mapped = logging.logger("mapped");

    GYLDAN_LOG_DEBUG(mapped, "file.sync_requested",
        "file", "segment-001",
        "sealed", false
    );
    GYLDAN_LOG(mapped, gl::Level::error, "file.sync_failed", "code", 5);

    logging.stop_and_drain();
}
```

Named macros cover trace, debug, info, warning, error and critical. The general
macro requires a constant-expression severity. Ordinary build/runtime guards
skip disabled argument evaluation while keeping every call type-checked.
Runtime thresholds are shared atomically by category handles.

Objects can provide lazy context fields:

```cpp
struct HandleState {
    std::string database;
    std::string handle;
    auto log_context() const {
        return [this](gyldan::log::RecordBuilder& entry) {
            entry.add("database", database, "handle", handle);
        };
    }
};

// Given an existing logging runtime:
auto state = std::make_shared<HandleState>(HandleState{"db-A", "handle-A"});
auto files_log = gl::with_context(logging.logger("files"), state);
GYLDAN_LOG_ERROR(files_log, "file.sync_failed", "code", 5);
```

`with_context` retains the owner and obtains its `log_context()` callback once.
The callback runs only on the producer after both guards pass. `entry.add`
captures owned values immediately; only those values reach the worker. The
callback borrows stable owner state, avoiding an owning back-reference. Do not
store the returned bound logger back inside its own owner.

An explicit `with_context(logger, owner_pin, callback)` overload supports other
object APIs. Copyable owning handle facades with `log_context()` can be passed
directly by value. Bound loggers compose; names must remain unique across all
context and statement fields. Concurrent producers may invoke the same const
callback concurrently, so its object reads must be thread-safe.

Background delivery copies borrowed payloads before returning, then renders on
one worker. Synchronous delivery uses the same interface. Both serialize
reporter calls. Payload/render/report failures are retained through
`last_failure()` and `statistics()`; they do not escape a logging macro.

`TextReporter` and `JsonReporter` combine a formatter with `StreamSink`.
`Reporter<Sink, Formatter>` supports other destinations; `FanoutReporter` sends
to multiple reporters even if one fails. Supply `Capture<T>` and `Render<T>`
policies for application types. File/OS integration belongs to supplied sinks
and gyldan-files. Applications must keep sink resources alive through shutdown.

The bounded background queue drops and counts events when full. Its byte charge
bounds queued records' accounted storage, not total process memory. Startup,
capture allocations, rendering and draining shutdown can still allocate or wait.
Reporters must not recursively log to, or stop, their own runtime.

See the [usage examples](dev-docs/API_USAGE_SKETCH.md),
[design and lifetime contract](dev-docs/DESIGN.md), and
[validation record](dev-docs/VALIDATION.md).
The [database integration](dev-docs/GYLDAN_INTEGRATION.md) describes the native
controls, database-local log directories, automatic identity fields and proposed
Python bindings. Its reconfigurable `Channel` uses a mutex to retain a destination
copy and releases the lock before invoking producer descriptions or submitting.

## Build and consume

```console
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Development presets allow a pinned GoogleTest download. Consumers do not fetch
test dependencies. CMake exports `gyldan::log` through both `add_subdirectory`
and `find_package(gyldan-log CONFIG REQUIRED)`. MSVC's conforming preprocessor
option is exported on that target for the standard variadic macros.

```cmake
find_package(gyldan-log 0.1 CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE gyldan::log)
```

An application may keep configuration in an integration-level registry and pass
bound logger handles through its contexts. This library imposes no global.
