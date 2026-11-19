# Database-scoped logging integration

Status: the generic logger, lazy context binding, native append sink and Shared
database routing are implemented. Files, Mapped and Shared emit the initial
diagnostics described below. The separate `gyldan-shared-py` plugin exposes
native catalog/session and logging controls to Python. Core model handles and
the object-layer native provider are not yet bound by that initial plugin.

## Native controls

```cpp
namespace s = gyldan::shared;
namespace gl = gyldan::log;
auto opened = s::open(database_path);
auto path = s::enable_logging(*opened.storage, gl::Level::debug);
auto root = opened.storage->get_handle("main");
auto logger = opened.storage->logger(root, "shared");
GYLDAN_LOG_INFO(logger, "application.started", "label", root.label());
s::set_log_level(*opened.storage, gl::Level::warning, "files");
s::disable_logging(*opened.storage); // Close admission and drain accepted records.

path = s::enable_logging_in(*opened.storage,
    gyldan::files::FolderPath::from_native(custom_directory), gl::Level::debug);
```

`Storage::logger(handle, category)` rejects a handle from another database and
returns a bound view outside the handle's owner. A stable integration object
holds the handle copy and provides the non-owning description callback. It is
invoked on the producer, never queued. Mapped unit contexts similarly bind a
unit description to their folder so downstream file records identify the handle.
Rebinding during recovery replaces that unit description rather than duplicating
reserved fields. Native categories are `files`, `mapped`, `journal` and `shared`.

The reconfigurable `Channel` pins its destination under a mutex at the start
of each logging call, along with its category and description binding.
The logger from `Runtime::logger()` retains its runtime and category.
Composed contexts retain their description callbacks and owners for that call.
The lock is released before checking the destination, evaluating event or
field expressions, invoking a description or submitting a record. Rebinding
a logger inside the call changes the binding for subsequent calls. The current
call submits its record or reports failure to the destination it pinned.
Replacement releases the old destination outside the mutex.

## Recommendation

Keep the existing first macro argument. The handle, or other object being
described, provides a lazy context-description lambda. A cached logger binds
the object's callback, its owner pin, database destination and category. Each
logging statement selects that context through its first argument; it does not
repeat the directory, UUID fields or a hand-written text prefix.

```cpp
// Native integration API; performed when a component is constructed.
auto files_log = storage.logger(handle, "files");

// Existing gyldan-log calling shape, inside that component's operations.
GYLDAN_LOG_ERROR(files_log, "file.sync_failed",
    "file", file_id,
    "access", access,
    "os_error", native_error_code
);
```

The macro requires a logger-like object with `build_levels`, `enabled`,
`submit` and `capture_failed`. The database-binding adapter forwards that
interface while attaching owned context fields to `submit`. No
database-specific logging macro or library-global current database is needed.
Database/handle knowledge remains in Gyldan integration, outside generic
gyldan-log. The generic binding and builder are implemented as `with_context`
and `RecordBuilder`. The two-argument binding obtains the object's
`log_context()` callback and retains its shared owner or owning handle facade.
An explicit owner-pin/callback overload supports other object APIs. The generic
binding has no Core/Shared dependency; README contains a complete setup example.

### Agreed lazy-description contract

The object's own description callback has this illustrative shape:

```cpp
// state is the object's stable internal state, not a movable wrapper.
auto describe = [&state](auto& entry) {
    entry.add(
        "database", state.database_uuid(),
        "handle", state.uuid()
    );
};
```

The object supplies the callback; application callers do not construct it.
The library's constant build guard and runtime category guard both precede
callback invocation and statement-field evaluation. Only an enabled statement
invokes the callback, synchronously on the producing thread at the call site.
The callback reads the object's current permitted state and adds named values.
Disabled statements still type-check the callback and its field policies.

The callback's reference to its own stable state is non-owning. A logger view
retains shared ownership of that state while invoking the callback. Storing
the lambda by value is fine; capturing an owning reference back to its own
owner would create a cycle and is prohibited. Neither a reference to a caller's
stack wrapper nor an unpinned escaped callback supplies the lifetime contract.

The complete record must own its field snapshots before submission. Neither
the lambda nor its object reference is queued for execution by the delivery
thread. The background worker only renders captured values and writes output.
Description/capture failures follow the existing logging-failure boundary;
partially described records must not be submitted.

## Identity, fields and scope

The existing Core handle interface supplies `database_uuid()`, `uuid()` and
`label()`. Use the UUIDs as authoritative identifiers; a label can be included
for readability. A label or filesystem path must not substitute for identity.

Handle-specific records receive `database` and `handle` fields automatically.
These are named fields, not an extra free-form prefix. The integration reserves
those keys so callers cannot accidentally attach contradictory identities.
Category remains independent, for example `files`, `mapped` or `journal`, so a
category threshold applies across the handles in one database.

Some operations genuinely have no logical handle yet: directory inventory,
database selection and early opening/recovery failures. Use a database/opening
context with an explicit scope and the known request/location evidence. Do not
invent a handle or attach the last globally active handle. Once identity is
known, subsequent records use the identified database/handle context.

If a file is owned by an ancestor or another unit, the executing handle and the
file's owner are separate facts. Keep the executing `handle`; record an
additional `owner_handle` when relevant.

## Destination and ownership

The database-bound default is a `logs` subdirectory inside the actual directory
containing the shared database files. Native Shared currently uses the
`.gyldan` subdirectory beneath the supplied open path. The log basename is the
selected root journal's full filename with `.log` appended, preserving its
existing extension. Different root journals therefore select different logs.

```text
<database-open-path>/
    .gyldan/                         shared database files
        <root-journal-filename>
        logs/
            <root-journal-filename>.log
```

There are two enabling forms: one selects this default directory, and the other
accepts a caller-selected destination directory. Both create the destination
directory if necessary and use the same root-journal-derived filename. The
override is a directory, not a complete output filename. Existing directories
are accepted; creation/opening errors are reported to the caller.

Open the output for append, preserving existing entries across enable calls,
restarts and simultaneous processes. Each entry includes the producing process
ID as well as the existing thread metadata. Capture that process identity on
the producer side through the native integration; the worker must not query a
live database object to obtain it. Database/handle identities remain fields.

Multiple processes may write the same log. The chosen approach is native
atomic append: render the entire record, including its terminating newline,
into one buffer and submit it in one native append write. Use `O_APPEND` on
POSIX and the native append-only/append-offset operation on Windows; do not
emulate append with a separate seek followed by a write. No additional
cross-process locking is prescribed for this path. Native OS operations stay
in gyldan-files; the generic logger does not acquire platform dependencies.

The complete-record guarantee applies to a fully completed single native
write. A short write must be detected: blindly retrying its remainder creates
another append between which another process may write. Failure handling must
report this through the diagnostic-failure mechanism and must not claim that
such retries preserve record atomicity. It may leave a partial record; this is
not a power-loss recovery or durable-delivery guarantee. Concurrent-process
and injected-short-write tests exercise the binding. A short write is reported
as a reporter failure with requested/written byte counts, without retrying its
remainder or changing the database operation's result.
Filesystems without native atomic append semantics, such as configurations of
NFS, are outside this guarantee. Rotation is outside this initial contract.
No process suffix is added to the agreed filename.

References: [POSIX append semantics](https://man7.org/linux/man-pages/man2/open.2.html),
[Windows append operation](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-writefile),
and [WG14 analysis of native Windows atomic append versus CRT append](https://www.open-std.org/JTC1/SC22/WG14/www/docs/n3059.pdf).

This database-local default supersedes the earlier per-user OS-directory idea
for database-bound records. OS-specific path handling and file operations stay
in Files and the platform bindings. A default for unrelated process-startup
diagnostics remains a separate decision.

Each database logging context owns, or safely retains, its destination runtime
and native output. Two databases open in one process retain their own contexts;
asynchronously queued records cannot be redirected by changing a global
"current database". A global registry/configuration service is possible, but
the logging call still carries the selected context explicitly.

Join/stop the relevant producers before draining and closing their logging
runtime. Retained logger handles then disable according to gyldan-log's existing
lifetime contract. Native file ownership does not involve Python file objects,
descriptors, callbacks or Python execution during delivery.

The append-only resource performs native writes directly; its `flush()` does
not imply a disk durability barrier. The sink is intentionally not a normal
instrumented database file, preventing recursive logging of its own output.
Catalog reserves the `logs` name during inventory so the default directory is
not inspected as a database file. Symlink handling remains ordinary filesystem
behavior; this feature adds no symlink checks or refusal policy.

## Python controls

The opened native session identifies the target. The generic facade forwards
controls to the selected plugin; it does not import a backend automatically:

```python
import gyldan
from gyldan_shared import Catalog
database = Catalog("./data").open()
actual_path = gyldan.enable_logging(database, level="warning")

actual_path = gyldan.enable_logging_in(
    database,
    directory="/chosen/log-directory",
    level="debug",
)

gyldan.set_log_level(database, "debug", category="files")
gyldan.set_log_level(database, "debug", category="mapped")
gyldan.disable_logging(database)
```

The Python and native enabling functions use the same two forms. Both return the resolved
file path, including the root-journal-derived basename. Opening a
destination is a control operation and reports failure normally. Later logging
failures remain diagnostic failures, separate from database transaction results.

Enabling only after `open` misses opening/recovery diagnostics. The templated
native open/create boundary accepts `Sources<Traits>::logging`, an optional
`LoggingSettings` containing the threshold and optional directory. It configures
the output after root-journal selection and before native recovery begins.
Failures before selection have no selected root-journal destination and are
returned normally; this implementation does not invent a separate fallback log.
The Python plugin passes these settings before native opening when its
`log_level` argument or `GYLDAN_ENABLE_LOGS` enables diagnostics. Environment
handling, exit registration and Python ownership belong to that plugin, not
gyldan-log. Creation's initial UnitFiles bootstrap also precedes root-journal
selection; the later native opening/recovery phase is covered.

## Passing context through components

1. Bind directory/destination and known database identity at open/create.
2. Derive a handle-specific context when opening/creating a logical handle.
3. Retain the appropriate category logger in each long-lived component or file
   wrapper. Shared already has explicit native-open/factory/store contexts in
   which the integration dependency can be carried.
4. Pass context explicitly to standalone operations that have no owning object.
5. Use that cached context as the first argument of each logging macro.

This adds plumbing where objects/dependencies are constructed and where a
standalone function needs it. It does not require a new parameter on every
existing model operation: methods can obtain the context from their object.

## Implemented initial instrumentation

Files records normal open requests/completions/failures, write requests/failures,
mapping requests/failures, synchronization requests/completions/failures, and
mapping-protection failures. Fields include the file path, access modes,
operation, ranges where relevant, and native error code/category. File mutexes
do not protect database context reads; producer descriptions use stable identity.

Mapped records activation durability requests for unsealed bodies and the root,
and skipped writes for sealed/admitted bodies, including the handle, file,
reason and relevant seal/admission state. It also records completed activation
durability. This exposes the decision behind the earlier read-only-handle flush
mistake; Files alone cannot explain that decision.

Shared records native opening start/completion/failure, existing recovery
observer phases, and background sealing scheduling/start/completion/failure.
Handle-specific records carry their unit identity. This links the high-level
decision to the low-level native failure. These are initial instrumentation
points, rather than a claim that every operation already has a log statement.

The logging output file itself must use a diagnostic-disabled Files binding.
Its writes cannot recursively generate events into the reporter currently
writing that file. This is per-sink isolation, not a global suppression of
unrelated filesystem diagnostics.
