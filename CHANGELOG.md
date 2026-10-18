# Changelog

## 0.2.0 -- 2026-10-18

Every 0.1.0 program keeps working. New members and methods only (appended, so designated
initializers still work); see "Upgrading from 0.1.0" in the README for the few behaviour changes.

### Added

- `Vehicle::vehicle_id`: PlateAPI's stable ID for the exact variant, on the primary vehicle and
  on every entry in `alternatives`.
- `LookupResult::match` (`exact`, `multiple`, `ambiguous`) and `LookupResult::candidate_ids()`.
- `PlateAPI::vehicle_by_id(id)` -> `VehicleRecord` for `GET /api/v1/vehicles/{vehicle_id}`.
- `VehiclesOptions::vehicle_type` (`"motorcycle"`) for the motorcycle cascade.
- `VehiclesResult::vehicles` and `VehiclesResult::vehicle_ids()` for the last cascade level.
- `PlateAPI::walk_vehicles(make, model, options, fn)` (callback, return `false` to stop) and
  `walk_vehicles(make, model, options)` (collecting): walk the cascade for one make and model
  (and its trims) and deliver each `vehicle_id` once, with `year_from` / `year_to`,
  `engine_contains`, `per_year`, `known` (resume) and `delay_ms` options.
- `RateLimit::topup_remaining` from the `X-Topup-Remaining` header.
- `BadRequestError` (400), `PermissionDeniedError` (403) and `NotFoundError` (404).
- `code()` and `request_id()` on every `PlateAPIError`, from the body or the `X-Request-ID`
  header.
- `ClientOptions::max_wait_seconds`: the longest `Retry-After` the SDK will sleep (default 60).
- `plateapi::VERSION` and `User-Agent: plateapi-cpp/<version>`.
- Offline test binary (`-DPLATEAPI_BUILD_TESTS=ON`, POSIX only).

### Fixed

- A monthly-quota 429 throws `QuotaExceededError` at once instead of sleeping for an hour and
  retrying.
- A `Retry-After` longer than `max_wait_seconds` throws instead of sleeping.
- `health()` makes a single attempt.
- Error messages are the API's own (`detail` / `error`), not a fixed string.
- A lookup that returns `code: "internal_error"` (not billed) is retried before it is returned.
- A non-JSON response body no longer throws a parse error from inside `lookup()` and friends.

### Changed

- `QuotaExceededError` now derives from `RateLimitError` (still a `PlateAPIError`).
- An empty API key is rejected by the constructor.

## 0.1.0 -- 2026-08-16

- First release: `lookup`, `vehicles`, `usage`, `logs`, `health`, retries with backoff.
