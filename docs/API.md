# The API

The application's logic and state live in **services** (`src/api`). The Qt
window is one front end. The headless host **skg-core** (`src/server`) is
another: any program can start it and drive the whole application with
JSON-RPC over stdin and stdout. A later web UI (in Electron, say) would be a
third, and would need no C++ changes to reach anything the window can do.

```
 Qt window (src/modules, src/app)      skg-core (src/server)     tests
        │ C++ calls, Qt signals              │ JSON-RPC lines       │ JSON
        ▼                                    ▼                      ▼
 ┌──────────────────────── api::Backend ─────────────────────────────────┐
 │  services: jobs study cases runs catalog map indicators tdvms         │
 │            features classification compare home settings earlyWarning │
 │  Dispatcher: every method, event and type, with its shape             │
 └───────────────────────────────────────────────────────────────────────┘
        ▼
 libraries: study, cbi, sfc, fx, analysis, tdvms, jobs, tools, ayzek
```

## Rules

1. **No Widgets in `src/api` or below it.** The configure step fails if
   `skg_api` or `skg-core` links Qt Widgets, even indirectly
   (`cmake/NoWidgets.cmake`). QtCore, QtGui (for drawing figures into files)
   and QtNetwork are fine. skg-core runs on the offscreen platform.
2. **Logic lives in a service, not in a page.** A page is layout, input and
   display. If something the page holds would also be needed by another
   front end, it belongs in the service: state that outlives a click, a
   queue, a filter, a computation, a check before a run, or a rule about what
   may be done next. The page calls the service's C++ methods and redraws
   on its signals.
3. **Everything that crosses the API is JSON-able.** Methods take and return
   library structs (or a service's own plain structs) that have a
   `toJson()`. They never take or return QVariant, a Qt model or a widget.
   Library types are converted in `api/convert.cpp`; a service's own types
   are converted in its own file.
4. **Every method, event and type is declared** with its shape in TypeScript
   notation (`Dispatcher::add`, `addEvent`, `addType`). The tests check every
   answer and every event against its declaration (`tests/apitest.h`), so
   the declarations cannot drift. `skg-core --typescript` writes them out
   as a `.d.ts` a TypeScript client compiles against.
5. **Long work is a job.** A method that starts work longer than a moment
   wraps it in a `Job` (usually a `TaskJob`), starts it with
   `JobsService::start()`, and answers at once with `{ jobId }`. Progress,
   log lines and the end arrive as `job.*` events. The service then sends
   its own result event (`runs.changed`, `catalog.loaded`, …).
6. **State a client shows has a change event.** For each one, the service
   (or the library object it wraps, like `StudyStore::changed`) also has a
   Qt signal of the same meaning that the window connects to.
   The service emits the signal and calls `emitEvent()` in the same place.
7. **A service never asks the user anything.** It answers with an `Error`
   whose `code` tells the caller what to ask (`study.locked`: "open it
   anyway?"). The caller asks, then calls again with the answer
   (`breakLock: true`). Dialogs stay in the pages.
8. **Secrets go in and never come out.** The TDVMS mailbox password can be
   set through the API but is never returned by it.

## Conventions

| What | How |
|---|---|
| Method names | `area.verb` in lower camelCase: `study.open`, `cases.addFromCatalog`, `runs.queueMissing` |
| Event names | `area.what`: `job.changed`, `study.changed`, `active.changed` |
| Keys | camelCase |
| Enums | lower camelCase strings, declared as a union type (`CellState`) |
| Times | ISO 8601 UTC with milliseconds, `"2023-02-06T01:17:34.000Z"`; an invalid time is `null`. A time sent without an offset is read as UTC |
| Missing numbers | `null` (NaN depth, unknown magnitude) |
| Paths | absolute, in the platform's own form; a study's stored relative paths come with their resolved form beside them (`catalog` / `catalogPath`) |
| Ids | strings for study objects (case, recipe ids); numbers for jobs |
| Big tables | as columns, not arrays of objects, when they can have more than a few thousand rows (catalogues, the map's quakes, comparison series): `{ epoch: number[], lat: number[], … }`. A time column is `epoch`, UTC seconds, so it is never mistaken for the ISO strings above |
| Figures | drawn by the backend into files (PNG or SVG); the answer gives the path |
| Text for people | translated into the application's language by the backend, like everything else the window shows: `tr("…")` in the service, or, for a text that keeps the translation it had on a page, a class with `Q_DECLARE_TR_FUNCTIONS(skg::ThatPage)` and `ThatPageText::tr("…")`. Never a helper that takes the text as a parameter: `lupdate` cannot see through it, the translation is dropped and the text shows in English (`tst_translatable` fails on one) |

### Errors

An error is `{ code, message, details? }`. `code` is stable and dotted. A
client decides what to do from the code; it shows the message. Common codes
are `params.invalid` (`details.param` names the parameter),
`rpc.unknownMethod`, `notFound`, `study.notOpen` and `failed`. A service's
own codes start with its area: `study.locked`, `study.openFailed`,
`runs.busy`.

### Parameters

A handler reads its parameters with `api::Params`. That class records the
first problem it meets, so a handler reads everything it needs and then
checks once:

```cpp
d.add({"cases.remove", "Removes cases and their runs.",
       "{ ids: string[]; keepRuns?: boolean }", "Study"},
      [this](const QJsonObject &params) -> Result {
        Params p(params);
        const QStringList ids = p.strings("ids");
        const bool keepRuns = p.boolean("keepRuns", false);
        if (!p.ok())
          return p.error();
        Error e;
        if (!remove(ids, keepRuns, &e))   // the C++ method the window calls too
          return e;
        return toJson(backend().store()->study());
      });
```

The handler does no work itself. It reads the parameters, calls the
service's C++ method (the same one the window calls), and converts the
answer.

## Adding to a service

1. Write the C++ method on the service, for example
   `bool CasesService::remove(const QStringList &ids, bool keepRuns, Error *)`.
   Move the logic out of the page into it, and keep it Widget-free.
2. If the method returns a new type, give the type a `toJson()` (and a
   `fromJson()` if clients send it back), and declare it with `addType` in
   `install()`.
3. Declare the method in `install()` with a one-sentence summary, the
   params type and the result type.
4. Make the page call the C++ method. Delete the page's copy of the logic.
   A service that reads something first or sends a first event does it in
   `started()`, which runs once every service is installed; never from its
   constructor, where its events are not declared yet.
5. Test the method through the dispatcher in `tests/tst_api_<area>.cpp`,
   using `ApiFixture`, `API_CALL`, `API_FAILS` and `API_CLEAN` (see
   `tests/apitest.h`). Every answer and event is checked against its
   declared shape there.

A page gets the backend from `AppContext::api` (made in `main.cpp` over the
same settings, jobs, study store and active case the window uses). Tests
that build pages without a backend can make one with
`api::Backend({settings, jobs, store, active})` and set `ctx.api`.

## skg-core

```
skg-core [--settings file.ini]   serve JSON-RPC 2.0 on stdin/stdout
skg-core --typescript            print the API as TypeScript declarations
skg-core --describe              print the API as JSON
```

skg-core takes one message per line, both ways. A request without an `id`
is a notification and gets no answer. Events arrive as the notification
`{"jsonrpc":"2.0","method":"event","params":{"name":…,"payload":…}}`. An API
error is JSON-RPC error `-32000` with the API error in `data`. The protocol's
own errors keep their numbers: `-32700` unreadable, `-32600` not a request,
`-32601` no such method, `-32602` bad params. skg-core ends when stdin
closes, and logs to stderr. `rpc.describe` gives the same contract as
`--describe`.

A study is open in one process at a time. skg-core and the window take the
same lock, so a front end that wants to open a study the window has open
gets `study.locked`.

skg-core speaks the language chosen in the settings (the window's, or those
of `--settings`); `settings.setLanguage` switches it while it runs. Not done
yet: skg-core is not packaged with releases.

## The reference and the TypeScript

Two files are generated from the declarations, so they always say what the
code does:

- [`docs/api-reference.md`](api-reference.md): every method, event and type,
  area by area, for people.
- `docs/api.d.ts`: the same as TypeScript, for a front end to compile against
  (`Methods["study.open"]["params"]`, `Events["job.changed"]`).

`cmake --build <build dir> --target api_docs` writes both again, and
`tst_api_core` fails while either is out of date. A new area of methods gets
its title and summary in `declareAreas()` (`api/backend.cpp`).
