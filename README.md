# PlateAPI C++ SDK

C++17 SDK for [PlateAPI](https://plateapi.com.au) -- Australian vehicle registration plate
lookup and the PlateAPI vehicle database.

## Requirements

- C++17 compiler (GCC 7+, Clang 5+, MSVC 2017+)
- CMake 3.14+
- libcurl
- nlohmann/json (fetched automatically by CMake)

## Build

```bash
mkdir build && cd build
cmake .. -DPLATEAPI_BUILD_EXAMPLES=ON
cmake --build .
```

Link your program with `-lplateapi -lcurl`. Add `-DPLATEAPI_BUILD_TESTS=ON` to build the offline
test binary (`./plateapi_tests`, POSIX only).

## Quick start

```cpp
#include <plateapi/client.hpp>
#include <iostream>

int main() {
    plateapi::PlateAPI client("pk_live_your_api_key");

    auto result = client.lookup("ABC123", "VIC");
    if (result.success && result.vehicle) {
        std::cout << result.vehicle->make.value_or("") << " "
                  << result.vehicle->model.value_or("") << " "
                  << result.vehicle->year_range.value_or("") << "\n";
        std::cout << result.vehicle->vehicle_id.value_or(0) << "\n";  // PlateAPI's stable ID for this variant
        std::cout << result.match.value_or("") << "\n";               // "exact", "multiple" or "ambiguous"
    }
}
```

Get a free API key (20 lookups a month, no card) at [plateapi.com.au/register](https://plateapi.com.au/register/).
Full API reference: [plateapi.com.au/docs](https://plateapi.com.au/docs/).

Nullable fields are `std::optional`. The option structs work with C++20 designated initializers
(`{.make = "TOYOTA"}`, as below) or plain member assignment.

## Plate lookup

```cpp
auto result = client.lookup("ABC123", "VIC");

result.success                            // true when a vehicle was found
result.match                              // "exact" | "multiple" | "ambiguous" (nullopt when not found)
result.vehicle->make                      // "TOYOTA"
result.vehicle->model                     // "HILUX"
result.vehicle->year_range                // "2015-2020" ("2020-ON" for models still in production)
result.vehicle->lowest_year               // 2015
result.vehicle->highest_year              // 2020 (nullopt for an open range)
result.vehicle->year                      // same as lowest_year
result.vehicle->body                      // "UTE" (may be nullopt)
result.vehicle->engine                    // "2.8L" (may be nullopt)
result.vehicle->description               // "15~20 TOYOTA HILUX 2.8L DIESEL"
result.vehicle->vehicle_id                // 1380801 (nullopt when the variant is not certain)
result.alternatives                       // other candidate variants, same fields, each with its own vehicle_id
result.candidate_ids()                    // every non-null vehicle_id, primary first: {1380801}
result.request_id                         // "req_7f3a9c1b4e8d2f6a0c5e" -- quote this when contacting support
result.duration_ms                        // 1509.96
result.sandbox                            // true only for the TEST123 sandbox plate
```

Valid states: `NSW`, `VIC`, `QLD`, `SA`, `WA`, `TAS`, `NT`, `ACT`. Plate and state are
upper-cased and trimmed for you; an unknown state throws `std::invalid_argument` before any
request.

### Not found

A plate that does not resolve is a normal result, not an exception. It is still HTTP 200 and it
still counts against your monthly quota (typos are common, so validate input first).

```cpp
auto result = client.lookup("ZZZ999", "NSW");
if (!result.success) {
    std::cout << result.code.value_or("") << "\n";    // "not_found"
    std::cout << result.error.value_or("") << "\n";   // human-readable message
}
```

### `vehicle_id` and `match`

Every vehicle in a lookup carries `vehicle_id`: PlateAPI's ID for the exact variant. It is stable
(the same variant always returns the same ID) and it is the same ID the vehicle database uses, so
you can link your own records (products, SKUs, fitment rows) to it. It is `nullopt` when the
variant could not be identified with certainty; an ID is never guessed.

`match` tells you how to read the result:

| `match` | Meaning | What to store |
|---------|---------|---------------|
| `exact` | one variant | `result.vehicle->vehicle_id` |
| `multiple` | several trims of one make and model, all on sale at the same time; `vehicle` is the first with its ID, the rest are in `alternatives` | all of `result.candidate_ids()`, or let the customer pick |
| `ambiguous` | candidates are different makes or models, or different generations; `vehicle->vehicle_id` is `nullopt` and `alternatives` lists every candidate (including the one shown as `vehicle`) with its ID | `result.candidate_ids()` (a picker is best) |

```cpp
auto result = client.lookup("ABC123", "VIC");
if (result.match == "exact") {
    save(*result.vehicle->vehicle_id);
} else {
    for (const auto& alt : result.alternatives)
        std::cout << alt.vehicle_id.value_or(0) << " " << alt.description.value_or("") << "\n";
    save_all(result.candidate_ids());
}
```

With `multiple` the primary `vehicle_id` identifies the first candidate, not necessarily the
plate's own trim. Lookup text (`make`, `model`, `description`) can be worded differently from the
record the ID points to: integrate on `vehicle_id`, not on text.

### Detailed lookup

```cpp
auto result = client.lookup("ABC123", "NSW", true);
std::cout << result.vehicle->detailed_description.value_or("") << "\n";
// "TOYOTA HILUX SR Auto or Manual AN120 AN130 05/2015~12/2020 4 Door UTE 4x4 DIESEL 2.8 litre, ..."
```

`detailed_description` may be `nullopt` for some vehicles even when requested.

### Rate limit headers

Each lookup result carries the quota headers from the response:

```cpp
result.rate_limit.limit            // monthly lookup allowance
result.rate_limit.remaining        // lookups left this period
result.rate_limit.plan             // "starter"
result.rate_limit.topup_remaining  // remaining top-up credits, only while they are being consumed
```

## Vehicle database

Starter plans and above. The database holds 23,000+ Australian-market car variants (225+ makes)
and 15,000+ motorcycles, scooters and ATVs (420+ makes). Queries do not consume lookup quota; they
have their own limit of 500 requests per minute.

### Cascade

`vehicles()` returns one level of the seven-level cascade. Each call narrows it: no options gives
the makes, `make` gives models, and so on down to full vehicle records with a `vehicle_id`.

```cpp
auto r = client.vehicles();                                                   // r.type == "make"
// r.data[0..3] == {"ABARTH", "ACE EV", "ACURA"}

r = client.vehicles({.make = "TOYOTA"});                                      // "model"
r = client.vehicles({.make = "TOYOTA", .model = "HILUX"});                    // "year"  (newest first, as digits)
r = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2019});      // "series"
r = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2019,
                     .series = "GUN126R -GUN126"});                           // "engine"
r = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2019,
                     .series = "GUN126R -GUN126",
                     .engine = "2.8L,  DIE 1GDFTV I4 16v DOHC I/C Turbo CRD {130kW}"});   // "variant"
r = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2019,
                     .series = "GUN126R -GUN126",
                     .engine = "2.8L,  DIE 1GDFTV I4 16v DOHC I/C Turbo CRD {130kW}",
                     .variant = "4D Ute -, 4WD MR0HA3CD  [THAILAND], AT/MT"});           // "vehicle"
r.vehicles        // {CascadeVehicle{vehicle_id = 1346446, select_text, description, long_description, raw}}
r.vehicle_ids()   // {1346446}
```

`VehiclesResult` fields: `success`, `type` (the level returned), `data` (each value as text:
names, years as digits, and the JSON of each record at the vehicle level), `vehicles` and
`vehicle_ids()` (filled at the vehicle level), `total`, `duration_ms`.

Rules worth knowing:

- Pass each value exactly as the previous level returned it. Values contain commas, double spaces,
  braces and brackets, and matching is case-sensitive. The SDK URL-encodes them for you.
- An empty-string series is a real value. Pass `.series = ""` to continue below it.
- Unknown values are not errors: you get `success == true` with an empty `data` vector. A `503`
  (database briefly unavailable) is retried by the SDK and then thrown as `ServerError`.
- Trims are filed as separate models (`HILUX`, `HILUX SR`, `HILUX SR5 EXTRA CAB`), so to cover a
  base model walk every model name that starts with it. `walk_vehicles()` below does this.
- The vehicle level is a list: a few paths return two records whose year ranges overlap in
  that year. Use each record's description and `vehicle_by_id()` to tell them apart.
- `vehicle_id` identifies the variant, not the year: a variant returns the same ID under every
  model year it was sold.

### Motorcycles

Motorcycles have their own cascade. Pass `.vehicle_type = "motorcycle"` on every level (`"car"`
is the default).

```cpp
r = client.vehicles({.vehicle_type = "motorcycle"});                                   // 420+ makes
r = client.vehicles({.make = "YAMAHA", .model = "MT-07", .vehicle_type = "motorcycle"});
```

A motorcycle plate lookup returns the same ID as the motorcycle cascade. Any other `vehicle_type`
throws `std::invalid_argument` before any request.

### One vehicle by ID

```cpp
auto record = client.vehicle_by_id(1380801);

record.vehicle_id        // 1380801
record.vehicle_type      // "car" or "motorcycle"
record.make              // "TOYOTA"
record.model             // "HILUX SR"
record.year_range        // "2015-2020"
record.lowest_year       // 2015
record.highest_year      // 2020 (nullopt for an open range)
record.years             // {2015, 2016, 2017, 2018, 2019, 2020}
record.description       // "15~20 TOYOTA HILUX 2.8L DIESEL"
record.long_description  // "TOYOTA HILUX 10/2015~04/2020"
record.series            // "GUN126R -GUN126"
record.engine            // "2.8L,  DIE 1GDFTV I4 16v DOHC I/C Turbo CRD {130kW}"
record.variant           // "SR,  4D Ute -, 4WD MR0KA3CD  [THAILAND], AT/MT"
record.body              // "UTE"
record.body_size         // "COMPACT" / "MEDIUM" / "FULL-SIZE" for SUVs, else nullopt
record.doors             // 4
record.drive             // "4WD", "AWD", "RWD", "FWD", "6X4", ...
record.transmission      // "AT", "MT", "AT/MT", "CVT", "DCT", "AMT"
record.detail            // "full" or "basic"
record.raw               // the vehicle object as JSON text, exactly as returned
```

- `detail == "basic"` means the vehicle has an ID but its full record has not been added yet:
  `series`, `variant` and `long_description` are `nullopt` and `years` is empty. The ID does not
  change when the full record is added.
- `body`, `body_size`, `doors`, `drive` and `transmission` are read from the variant name and are
  `nullopt` when it does not carry them.
- A retired ID that was merged into another returns the current record, so `record.vehicle_id` can
  differ from the ID you asked for. Compare them if you care.
- An unknown ID throws `NotFoundError` (code `not_found`). A negative ID throws
  `std::invalid_argument` before any request.
- The sandbox plate `TEST123` returns `vehicle_id` 1380801, a real record, so you can test this
  call without using quota.

## Walking the cascade

`walk_vehicles()` collects every `vehicle_id` for one make and model: it walks models, years,
series, engines, variants and vehicles for you and hands you each vehicle the first time it is
seen. This is how you map existing fitment text (make, model, years, engine) to PlateAPI IDs once.

```cpp
client.walk_vehicles("TOYOTA", "HILUX",
    {.year_from = 2015, .year_to = 2020, .engine_contains = "2.8L"},
    [](const plateapi::WalkedVehicle& v) {
        std::cout << v.vehicle_id << " " << v.model << " " << v.year << " " << v.series << " "
                  << v.engine << " " << v.variant << "\n";
        return true;   // false stops the walk
    });

// or collect everything:
std::vector<plateapi::WalkedVehicle> all = client.walk_vehicles("TOYOTA", "HILUX", {.year_from = 2019});
```

| Option | Default | Meaning |
|--------|---------|---------|
| `make`, `model` (arguments) | required | base model; must be non-empty |
| `trims` | `true` | also walk every model name starting with `model + " "` (`HILUX SR`, `HILUX SR5 EXTRA CAB`). `false` walks `model` only and skips the models request |
| `year_from`, `year_to` | none | inclusive model-year window; `std::invalid_argument` if from > to |
| `engine_contains` | none | only engines whose name contains this text (case-insensitive), e.g. `"2.8L"` or `"DIE"` |
| `vehicle_type` | none | `"motorcycle"` for the motorcycle cascade |
| `per_year` | `false` | deliver one row per vehicle per model year instead of one row per vehicle (for year-level master lists) |
| `known` | `nullptr` | pointer to a `std::set<WalkKey>` (`{vehicle_id, year}`, year 0 unless `per_year`) of vehicles already handled; they are not delivered again and the set is updated in place (resume an interrupted walk) |
| `delay_ms` | `150` | milliseconds to pause after each request; the default stays under 500 requests/minute |

Each `WalkedVehicle` has `vehicle_id`, `make`, `model` (the exact model name it was found under),
`year`, `series`, `engine`, `variant` (the cascade's `select_text`), `description`,
`long_description`, `vehicle_type` and `raw` (the `CascadeVehicle` record). The path fields are
where the vehicle was first seen; with `per_year` you get a row for every year.

Results arrive as they are found. Return `false` from the callback to stop early. Errors are thrown
at the point they happen; everything already delivered stays with you and `known` is up to date. A
`429` whose `Retry-After` is longer than `max_wait_seconds` (60 by default) throws
`RateLimitError` immediately rather than sleeping, so a long walk never sits silently. Catch it,
save your progress and resume later with `known`.

A Hilux walk (all trims, all years) is about 350 requests and takes a minute or two at the default
delay; a single make and model with a year window is usually a few seconds.

### Example: stream IDs to a CSV, resumable

```cpp
#include <fstream>
#include <set>
#include <sstream>

#include <plateapi/client.hpp>

int main() {
    const std::string filename = "hilux.csv";
    std::set<plateapi::WalkKey> known;
    {
        std::ifstream in(filename);
        std::string line;
        std::getline(in, line);  // header
        while (std::getline(in, line))
            known.insert({std::stoll(line.substr(0, line.find(','))), 0});
    }

    std::ofstream out(filename, std::ios::app);
    if (known.empty()) out << "vehicle_id,make,model,year,series,engine,variant\n";

    plateapi::PlateAPI client(std::getenv("PLATEAPI_KEY"));
    try {
        client.walk_vehicles("TOYOTA", "HILUX", {.known = &known},
            [&out](const plateapi::WalkedVehicle& v) {
                out << v.vehicle_id << ',' << v.make << ',' << '"' << v.model << '"' << ',' << v.year << ','
                    << '"' << v.series << '"' << ',' << '"' << v.engine << '"' << ',' << '"' << v.variant << '"' << '\n';
                out.flush();
                return true;
            });
    } catch (const plateapi::RateLimitError& e) {
        std::cerr << "rate limited, retry in " << e.retry_after().value_or(0) << " s; "
                  << known.size() << " rows saved\n";
    }
}
```

Run it again later and it continues where it stopped.

### Linking products (SKUs) to vehicles

Keep a many-to-many table `(sku, vehicle_id)`. Walk the cascade once per fitment line to fill it,
then on each plate lookup query the table by `result.vehicle->vehicle_id` (or every ID in
`result.candidate_ids()` when `match` is `multiple`). Store IDs, not text. The full guide is at
[plateapi.com.au/docs/vehicles](https://plateapi.com.au/docs/vehicles/#vehicles-skus).

## Keeping vehicle IDs current

After the first walk you never need to walk the cascade again just to stay current.
`all_vehicle_changes()` returns every vehicle added, updated or merged since a moment, oldest
first. Store its `until` and pass it as `since` on the next sync.

```cpp
#include <cstdlib>
#include <fstream>
#include <string>

#include <plateapi/client.hpp>

int main() {
    const std::string state_file = "plateapi-sync.txt";
    std::string since = "2026-11-06";  // first run: the day of your first walk
    {
        std::ifstream in(state_file);
        std::string saved;
        if (std::getline(in, saved) && !saved.empty()) since = saved;
    }

    plateapi::PlateAPI client(std::getenv("PLATEAPI_KEY"));
    auto result = client.all_vehicle_changes({.since = since});
    for (const auto& c : result.changes) {
        if (c.change == "merged") {
            // repoint anything stored against *c.vehicle_id to *c.merged_into
        } else if (c.change == "added") {
            // a new ID; client.vehicle_by_id(*c.vehicle_id) if you need the full record
        } else {  // "updated"
            // c.new_years lists new model years; re-fetch the record if you store it
        }
    }

    std::ofstream out(state_file);
    out << result.until.value_or(since) << "\n";
}
```

Each `VehicleChange` has:

| Field | Meaning |
|-------|---------|
| `vehicle_id` | the vehicle that changed (for `merged`, the retired duplicate) |
| `change` | `"added"`, `"updated"` or `"merged"` |
| `changed_at` | when it happened, UTC, e.g. `"2026-11-18T03:12:44.120318Z"` |
| `new_years` | model years that are new: all of them for `added` (empty while the record is `"basic"`), the added ones for `updated` (empty when only the record changed), empty for `merged` |
| `merged_into` | for `merged`, the ID the duplicate now resolves to; `nullopt` otherwise |
| `vehicle_type`, `make`, `model`, `year_range`, `detail` | a slim summary, as in the full record (for `merged`, of `merged_into`) |
| `raw` | the change object as JSON text, exactly as returned |

`VehicleChangesResult` fields: `success`, `since`, `until`, `type`, `count`, `changes`,
`has_more`, `next_cursor`, `duration_ms`. From `all_vehicle_changes()`, `changes` holds every
page in order, `count` is their total, `has_more` is `false`, `next_cursor` is `nullopt` and
`duration_ms` is the sum of the pages.

- `since` is an ISO 8601 string: a date (`"2026-11-01"`) or a date-time
  (`"2026-11-01T00:00:00Z"`; no offset means UTC). Formatting a `std::chrono` time is up to you.
- Changes go back 90 days and start on 2026-10-20; an older `since` throws `BadRequestError`
  with the reason. Sync at least once a month.
- Cars and motorcycles are separate feeds: pass `.vehicle_type = "motorcycle"` for bikes.
- A vehicle first seen on a plate lookup appears as `added` with `detail` `"basic"`, then as
  `updated` when its full record arrives. Vehicle IDs are never deleted.
- To page yourself, `vehicle_changes({.since = since, .limit = 100})` returns one page; while
  `has_more` is true, call `vehicle_changes({.cursor = result.next_cursor})`. `until` is the same
  on every page. `all_vehicle_changes()` ignores `cursor`.
- No `since` and no `cursor`, a `vehicle_type` other than `"car"` / `"motorcycle"`, or a `limit`
  outside 1 to 100 throws `std::invalid_argument` before any request. If the API says
  `has_more` but sends no new `next_cursor`, `all_vehicle_changes()` throws `PlateAPIError`
  instead of looping.
- Starter plan or above (Free and Lite throw `PermissionDeniedError`). Never counted against
  your lookup quota; shares the 500 requests/minute vehicle database limit.

## Account

### Usage

```cpp
auto usage = client.usage();
usage.plan               // "starter"
usage.monthly_limit      // 600
usage.used_this_month    // 12
usage.remaining          // 588
usage.percent_used       // 2.0
usage.rate_limit_per_min // 10
usage.period_start       // "2026-09-07 00:00:00" (UTC)
usage.period_end         // nullopt when there is no billing period (free plan)
usage.days_remaining     // nullopt when there is no billing period
usage.last_lookup_at     // "2026-10-03 03:20:02"
usage.topup_credits      // remaining purchased top-up lookups
usage.cancel_at_period_end, usage.cancel_at
```

### Lookup history

```cpp
auto logs = client.logs({.limit = 50, .offset = 0, .since = "2026-10-01T00:00:00"});
for (const auto& entry : logs.logs) {
    std::cout << entry.created_at.value_or("") << " " << entry.plate.value_or("") << " "
              << entry.state.value_or("") << " " << entry.success << " "
              << entry.duration_ms.value_or(0) << " " << entry.request_id.value_or("") << "\n";
}
std::cout << logs.count << " of " << logs.total << "\n";
```

`limit` is at most 500. `since` / `until` are ISO 8601 UTC. `.success = true` / `false` filters
found / not found. `LogEntry` fields: `plate`, `state`, `success` (1 or 0), `error`,
`duration_ms`, `make`, `model`, `year`, `client_ip`, `request_id`, `created_at`.

### Health

```cpp
client.health().status   // "ok"
```

No key is sent, no quota is used, and the call makes a single attempt.

## Sandbox

Plate `TEST123` with any state returns a fixed vehicle instantly: free, no quota, no rate limit.
A valid key is still required. Use it in integration tests and CI.

```cpp
auto result = client.lookup("TEST123", "VIC");
result.sandbox                                        // true
result.vehicle->vehicle_id                            // 1380801
client.vehicle_by_id(*result.vehicle->vehicle_id).model   // "HILUX SR"
```

## Errors

All exceptions derive from `PlateAPIError` (a `std::runtime_error`) and carry `status_code()`,
`code()` (the API's machine code when it sent one) and `request_id()`. Messages (`what()`) are
the API's own.

| Exception | HTTP | When |
|-----------|------|------|
| `BadRequestError` | 400 | invalid plate, state, cascade parameter, vehicle ID or changes feed parameter (`since` too old, bad `cursor`) |
| `AuthenticationError` | 401 | missing, invalid or deactivated key; email not verified |
| `PermissionDeniedError` | 403 | IP not on the key's allowlist, account banned, or vehicle database on a Free / Lite plan |
| `NotFoundError` | 404 | `vehicle_by_id()` with an unknown ID |
| `RateLimitError` | 429 | per-minute limit; `retry_after()` in seconds |
| `QuotaExceededError` | 429 | monthly quota used up (derives from `RateLimitError`; `retry_after()` is 3600) |
| `ServerError` | 5xx | after retries; `code()` is `lookup_failed` or `unavailable` when the API sent one, `retry_after()` when it sent a header |
| `PlateAPIError` | other | connection failures, timeouts, unexpected statuses |

```cpp
try {
    auto result = client.lookup("ABC123", "VIC");
} catch (const plateapi::QuotaExceededError& e) {
    std::cerr << "monthly quota used up: " << e.what() << "\n";
} catch (const plateapi::RateLimitError& e) {
    std::cerr << "slow down, retry in " << e.retry_after().value_or(0) << " seconds\n";
} catch (const plateapi::AuthenticationError& e) {
    std::cerr << "key problem: " << e.what() << "\n";
} catch (const plateapi::ServerError& e) {
    std::cerr << "temporary failure, not billed: " << e.code().value_or("") << " "
              << e.request_id().value_or("") << "\n";
} catch (const plateapi::PlateAPIError& e) {
    std::cerr << "error " << e.status_code() << ": " << e.what() << "\n";
}
```

Catch `QuotaExceededError` before `RateLimitError`, as above. A lookup that cannot be completed
(`503`, code `lookup_failed`) is never billed; retry it after a few seconds. A `200` with
`code: "internal_error"` is also not billed and is retried by the SDK before it is returned.

## Retries and waiting

| Response | Behaviour |
|----------|-----------|
| connection error, timeout | retried up to `max_retries` with backoff (1 s, 2 s, 4 s plus jitter), then `PlateAPIError` |
| 400 / 401 / 403 / 404 | thrown at once, no retry |
| 429 monthly quota | `QuotaExceededError` at once, no sleep |
| 429 other | sleeps `Retry-After` (backoff if absent) and retries; if `Retry-After` is longer than `max_wait_seconds` or retries are used up, `RateLimitError` |
| 5xx | same rule, then `ServerError` |
| 200 lookup with `internal_error` | retried with backoff, then returned |

```cpp
plateapi::PlateAPI client("pk_live_your_api_key", {
    .base_url = "https://api.plateapi.com.au",  // default
    .timeout_seconds = 30,                      // per request
    .max_retries = 3,                           // retries after the first attempt
    .max_wait_seconds = 60.0,                   // longest Retry-After to sleep; std::nullopt waits any length
});
```

Every request sends `User-Agent: plateapi-cpp/<version>` (`plateapi::VERSION`).

## Safety

- No raw pointers or manual memory management
- RAII for all resources (curl handles, slist)
- `std::optional` for all nullable fields (no null pointer dereference)
- Bounds-safe string operations throughout (no buffer overflows)
- `std::string` only, no C-style char* buffers
- Move semantics, non-copyable client (prevents accidental curl handle sharing)
- All numeric conversions wrapped in try/catch

## Upgrading from 0.1.0

Everything written against 0.1.0 keeps working: no public name, signature, field or exception
class was removed, and new struct members were appended so designated initializers still work.
New in 0.2.0: `vehicle_id`, `match`, `candidate_ids()`, `vehicle_by_id()`, `walk_vehicles()`,
`vehicle_type = "motorcycle"`, `vehicles` / `vehicle_ids()` on cascade results,
`topup_remaining`, `BadRequestError`, `PermissionDeniedError`, `NotFoundError`, `code()` and
`request_id()` on every exception, `max_wait_seconds`, `plateapi::VERSION`.

Behaviour changes to be aware of:

- A monthly-quota `429` now throws `QuotaExceededError` immediately. 0.1.0 only recognised a
  body code the API does not send, so it slept for an hour and retried. `QuotaExceededError`
  now derives from `RateLimitError`, so a `RateLimitError` handler catches both, as it
  effectively did before.
- A `Retry-After` longer than `max_wait_seconds` (60) throws instead of sleeping. Pass
  `.max_wait_seconds = std::nullopt` for the old behaviour.
- `health()` makes one attempt.
- Error messages are the API's `detail` / `error` text instead of fixed strings.
- 400, 403 and 404 throw `BadRequestError`, `PermissionDeniedError` and `NotFoundError` (all
  derive from `PlateAPIError`, which 0.1.0 threw).
- An empty API key throws `std::invalid_argument` from the constructor.

See [CHANGELOG.md](CHANGELOG.md).

## Links

- [API documentation](https://plateapi.com.au/docs/)
- [Vehicle database and vehicle IDs](https://plateapi.com.au/docs/vehicles/)
- [OpenAPI spec](https://plateapi.com.au/openapi.json)
- [Pricing](https://plateapi.com.au/pricing/)
- [Dashboard](https://plateapi.com.au/dashboard/)
- [Status page](https://plateapi.com.au/status/)
- [Support](mailto:support@plateapi.com.au)
