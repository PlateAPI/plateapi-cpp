# PlateAPI C++ SDK

C++17 SDK for [PlateAPI](https://plateapi.com.au) -- Australian vehicle registration plate lookup.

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

## Quick start

```cpp
#include <plateapi/client.hpp>
#include <iostream>

int main() {
    plateapi::PlateAPI client("pk_live_your_api_key");

    auto result = client.lookup("ABC123", "VIC");
    if (result.success && result.vehicle) {
        std::cout << result.vehicle->make.value_or("") << " "
                  << result.vehicle->model.value_or("") << "\n";
    }
}
```

Link with `-lplateapi -lcurl`.

## Plate lookup

```cpp
auto result = client.lookup("ABC123", "VIC");

std::cout << result.success;                                    // true
std::cout << result.vehicle->make.value_or("");                 // "TOYOTA"
std::cout << result.vehicle->model.value_or("");                // "HILUX"
std::cout << result.vehicle->year.value_or(0);                  // 2015
std::cout << result.vehicle->year_range.value_or("");           // "2015 - 2023"
std::cout << result.vehicle->lowest_year.value_or(0);           // 2015
std::cout << result.vehicle->highest_year.value_or(0);          // 2023
std::cout << result.vehicle->body.value_or("");                 // "UTILITY"
std::cout << result.vehicle->engine.value_or("");               // "2.8L"
std::cout << result.vehicle->description.value_or("");          // "TOYOTA HILUX UTILITY 2.8L"
std::cout << result.duration_ms.value_or(0);                    // 2451.3
std::cout << result.source.value_or("");                        // "plateapi"
std::cout << result.request_id.value_or("");                    // "req_7f3a9c1b4e..."
```

Valid states: `NSW`, `VIC`, `QLD`, `SA`, `WA`, `TAS`, `NT`, `ACT`.

## Detailed lookup

```cpp
auto result = client.lookup("ABC123", "NSW", true);
if (result.success) {
    std::cout << result.vehicle->detailed_description.value_or("") << "\n";
    std::cout << result.vehicle->series.value_or("") << "\n";
}
```

## Multiple matches

```cpp
auto result = client.lookup("ABC123", "VIC");
for (const auto& alt : result.alternatives) {
    std::cout << "Also matched: " << alt.make.value_or("") << " "
              << alt.model.value_or("") << " ("
              << alt.year_range.value_or("") << ")\n";
}
```

## Vehicle database

Browse the full vehicle database (32,000+ vehicles, 213 makes). Each call narrows the cascade through all 7 levels. Paid plans only, no quota consumed.

```cpp
// Step 1: All makes
auto makes = client.vehicles();
// makes.type == "make", makes.data == ["ABARTH", "AC", ...]

// Step 2: Models for a make
auto models = client.vehicles({.make = "TOYOTA"});

// Step 3: Years
auto years = client.vehicles({.make = "TOYOTA", .model = "HILUX"});

// Step 4: Series
auto series = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2020});

// Step 5: Engines
auto engines = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2020,
                                .series = "SR5"});

// Step 6: Variants
auto variants = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2020,
                                  .series = "SR5", .engine = "2.8L"});

// Step 7: Full vehicle details
auto vehicles = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2020,
                                  .series = "SR5", .engine = "2.8L",
                                  .variant = "4x4 Double Cab"});
```

For vehicles without a series code, pass an empty string:

```cpp
auto result = client.vehicles({.make = "TOYOTA", .model = "HILUX", .year = 2020,
                                .series = ""});
```

## Check usage

```cpp
auto usage = client.usage();
std::cout << usage.used_this_month << "/" << usage.monthly_limit << " lookups used\n";
std::cout << usage.remaining << " remaining\n";
std::cout << usage.percent_used.value_or(0) << "% used\n";
std::cout << "Plan: " << usage.plan.value_or("") << "\n";
std::cout << "Rate limit: " << usage.rate_limit_per_min << "/min\n";
std::cout << "Period: " << usage.period_start.value_or("") << " to "
          << usage.period_end.value_or("") << "\n";
std::cout << "Days remaining: " << usage.days_remaining.value_or(0) << "\n";
std::cout << "Top-up credits: " << usage.topup_credits << "\n";
```

## Request logs

```cpp
// Last 10 lookups
auto logs = client.logs({.limit = 10});
for (const auto& entry : logs.logs) {
    std::cout << entry.created_at.value_or("") << " | "
              << entry.plate.value_or("") << " ("
              << entry.state.value_or("") << ") | "
              << (entry.success ? "found" : "not found") << " | "
              << entry.duration_ms.value_or(0) << "ms\n";
}
std::cout << "Showing " << logs.count << " of " << logs.total << " total\n";
```

### Filtering

```cpp
// Filter by plate
auto plate_logs = client.logs({.plate = "ABC123"});

// Only failed lookups
auto failed = client.logs({.success = false});

// Time range
auto july = client.logs({.since = "2026-07-01T00:00:00",
                          .until = "2026-07-31T23:59:59"});

// Pagination
auto page1 = client.logs({.limit = 50, .offset = 0});
auto page2 = client.logs({.limit = 50, .offset = 50});
```

## Health check

No authentication required, no quota consumed.

```cpp
auto health = client.health();
std::cout << health.status << "\n";  // "ok"
```

## Rate limits

```cpp
auto result = client.lookup("ABC123", "VIC");
if (result.rate_limit.remaining) {
    std::cout << "Lookups remaining: " << *result.rate_limit.remaining << "\n";
}
if (result.rate_limit.remaining && *result.rate_limit.remaining < 50) {
    std::cerr << "Warning: quota running low\n";
}
```

## Error handling

```cpp
try {
    auto result = client.lookup("ABC123", "VIC");
} catch (const plateapi::AuthenticationError& e) {
    std::cerr << "Invalid API key\n";
} catch (const plateapi::QuotaExceededError& e) {
    std::cerr << "Monthly quota exceeded\n";
} catch (const plateapi::RateLimitError& e) {
    std::cerr << "Rate limited";
    if (e.retry_after())
        std::cerr << ", retry after " << *e.retry_after() << "s";
    std::cerr << "\n";
} catch (const plateapi::ServerError& e) {
    std::cerr << "Server error (" << e.status_code() << ")\n";
} catch (const plateapi::PlateAPIError& e) {
    std::cerr << "API error: " << e.what() << " (status " << e.status_code() << ")\n";
}
```

## Retry behaviour

The SDK automatically retries on:
- Connection errors
- Timeouts
- 429 rate limit responses (waits for Retry-After header)
- 5xx server errors

Default: 3 retries with exponential backoff and jitter. Configure with:

```cpp
plateapi::PlateAPI client("pk_live_your_api_key", {
    .base_url = "https://api.plateapi.com.au",
    .timeout_seconds = 60,
    .max_retries = 5,
});
```

## Sandbox

Use plate `TEST123` with any state for testing. Returns a fixed response instantly, no quota consumed.

```cpp
auto result = client.lookup("TEST123", "VIC");
// result.sandbox == true
// result.success == true
// result.vehicle->make == "TOYOTA"
```

## Safety

- No raw pointers or manual memory management
- RAII for all resources (curl handles, slist)
- `std::optional` for all nullable fields (no null pointer dereference)
- Bounds-safe string operations throughout (no buffer overflows)
- `std::string` only, no C-style char* buffers
- Move semantics, non-copyable client (prevents accidental curl handle sharing)
- All numeric conversions wrapped in try/catch

## Links

- [API Documentation](https://plateapi.com.au/docs)
- [Pricing](https://plateapi.com.au/pricing)
- [Dashboard](https://plateapi.com.au/dashboard)
- [Sign up for free](https://plateapi.com.au/register)
- [Status page](https://plateapi.com.au/status)
- [GitHub](https://github.com/PlateAPI)
