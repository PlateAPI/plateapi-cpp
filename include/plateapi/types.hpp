#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace plateapi {

struct Vehicle {
    std::optional<std::string> make;
    std::optional<std::string> model;
    std::optional<int> year;
    std::optional<std::string> year_range;
    std::optional<int> lowest_year;
    std::optional<int> highest_year;
    std::optional<std::string> body;
    std::optional<std::string> engine;
    std::optional<std::string> series;
    std::optional<std::string> description;
    std::optional<std::string> detailed_description;
    // PlateAPI's stable ID for this exact variant. Empty when the variant is not certain.
    std::optional<long long> vehicle_id;
};

struct RateLimit {
    std::optional<int> limit;
    std::optional<int> remaining;
    std::optional<std::string> plan;
    // Remaining top-up credits, only while they are being consumed.
    std::optional<long long> topup_remaining;
};

struct LookupResult {
    bool success = false;
    std::optional<Vehicle> vehicle;
    std::vector<Vehicle> alternatives;
    std::optional<std::string> source;
    std::optional<double> duration_ms;
    bool sandbox = false;
    std::optional<std::string> code;
    std::optional<std::string> error;
    std::optional<std::string> request_id;
    RateLimit rate_limit;
    // "exact", "multiple" or "ambiguous"; empty when not found.
    std::optional<std::string> match;

    // Every non-null vehicle_id, the primary vehicle first then the alternatives, without
    // duplicates. Empty when nothing was found.
    std::vector<long long> candidate_ids() const {
        std::vector<long long> ids;
        auto add = [&ids](const Vehicle& v) {
            if (v.vehicle_id && std::find(ids.begin(), ids.end(), *v.vehicle_id) == ids.end())
                ids.push_back(*v.vehicle_id);
        };
        if (vehicle) add(*vehicle);
        for (const auto& alt : alternatives) add(alt);
        return ids;
    }
};

// One record at the vehicle level of the cascade.
struct CascadeVehicle {
    std::optional<long long> vehicle_id;
    std::optional<std::string> select_text;
    std::optional<std::string> description;
    std::optional<std::string> long_description;
    // The record as JSON text, exactly as returned.
    std::string raw;
};

struct VehiclesResult {
    bool success = false;
    std::optional<std::string> type;
    // Each value as text: names at most levels, years as digits, and the JSON of each record
    // at the vehicle level (see vehicles for the parsed form).
    std::vector<std::string> data;
    int total = 0;
    std::optional<double> duration_ms;
    // Parsed records at the vehicle level; empty at other levels.
    std::vector<CascadeVehicle> vehicles;

    // vehicle_id of each record at the vehicle level; empty at other levels.
    std::vector<long long> vehicle_ids() const {
        std::vector<long long> ids;
        for (const auto& v : vehicles)
            if (v.vehicle_id) ids.push_back(*v.vehicle_id);
        return ids;
    }
};

struct VehiclesOptions {
    std::optional<std::string> make;
    std::optional<std::string> model;
    std::optional<int> year;
    std::optional<std::string> series;
    std::optional<std::string> engine;
    std::optional<std::string> variant;
    // "car" (default) or "motorcycle".
    std::optional<std::string> vehicle_type;
};

// One vehicle from GET /api/v1/vehicles/{vehicle_id}.
struct VehicleRecord {
    std::optional<long long> vehicle_id;
    std::optional<std::string> vehicle_type;
    std::optional<std::string> make;
    std::optional<std::string> model;
    std::optional<std::string> year_range;
    std::optional<int> lowest_year;
    std::optional<int> highest_year;
    std::vector<int> years;
    std::optional<std::string> description;
    std::optional<std::string> long_description;
    std::optional<std::string> series;
    std::optional<std::string> engine;
    std::optional<std::string> variant;
    std::optional<std::string> body;
    std::optional<std::string> body_size;
    std::optional<int> doors;
    std::optional<std::string> drive;
    std::optional<std::string> transmission;
    // "full" or "basic".
    std::optional<std::string> detail;
    // The vehicle object as JSON text, exactly as returned.
    std::string raw;
};

// Identifies a walked vehicle in WalkOptions::known: {vehicle_id, year}; year is 0 unless
// per_year is set.
using WalkKey = std::pair<long long, int>;

struct WalkOptions {
    // Also walk every model name starting with model + " ". Default true.
    bool trims = true;
    std::optional<int> year_from;
    std::optional<int> year_to;
    // Only engines whose name contains this text (case-insensitive).
    std::optional<std::string> engine_contains;
    // "motorcycle" for the motorcycle cascade.
    std::optional<std::string> vehicle_type;
    // One result per vehicle per model year instead of one per vehicle.
    bool per_year = false;
    // Vehicles already handled; they are not delivered again and the set is updated in place,
    // so an interrupted walk can be resumed. Optional.
    std::set<WalkKey>* known = nullptr;
    // Milliseconds to pause after each request. Default 150.
    int delay_ms = 150;
};

struct WalkedVehicle {
    long long vehicle_id = 0;
    std::string make;
    std::string model;
    int year = 0;
    std::string series;
    std::string engine;
    std::string variant;
    std::optional<std::string> description;
    std::optional<std::string> long_description;
    std::string vehicle_type;
    CascadeVehicle raw;
};

// One entry of the changes feed (GET /api/v1/vehicles/changes): a vehicle ID plus a slim
// summary. For "merged", vehicle_id is the retired duplicate and merged_into the ID it now
// resolves to (the summary describes merged_into).
struct VehicleChange {
    std::optional<long long> vehicle_id;
    // "added", "updated" or "merged".
    std::optional<std::string> change;
    // When it happened, UTC, e.g. "2026-11-18T03:12:44.120318Z".
    std::optional<std::string> changed_at;
    // Model years that are new; empty for "merged" and when only the record changed.
    std::vector<int> new_years;
    std::optional<long long> merged_into;
    std::optional<std::string> vehicle_type;
    std::optional<std::string> make;
    std::optional<std::string> model;
    std::optional<std::string> year_range;
    // "full" or "basic".
    std::optional<std::string> detail;
    // The change object as JSON text, exactly as returned.
    std::string raw;
};

// A page of the changes feed (or, from all_vehicle_changes(), the whole window). Store until
// and pass it as since on the next sync.
struct VehicleChangesResult {
    bool success = false;
    std::optional<std::string> since;
    std::optional<std::string> until;
    std::optional<std::string> type;
    int count = 0;
    std::vector<VehicleChange> changes;
    bool has_more = false;
    std::optional<std::string> next_cursor;
    std::optional<double> duration_ms;
};

struct VehicleChangesOptions {
    // ISO 8601 date or date-time ("2026-11-01", "2026-11-01T00:00:00Z"; no offset = UTC).
    // Required unless cursor is given.
    std::optional<std::string> since;
    // "car" (default) or "motorcycle".
    std::optional<std::string> vehicle_type;
    // next_cursor of the previous page. Ignored by all_vehicle_changes().
    std::optional<std::string> cursor;
    // Changes per page, 1 to 100 (the API's default is 100).
    std::optional<int> limit;
};

struct Usage {
    std::optional<std::string> email;
    std::optional<std::string> plan;
    int monthly_limit = 0;
    int used_this_month = 0;
    int remaining = 0;
    std::optional<double> percent_used;
    int rate_limit_per_min = 0;
    std::optional<std::string> last_lookup_at;
    std::optional<std::string> period_start;
    std::optional<std::string> period_end;
    std::optional<int> days_remaining;
    bool cancel_at_period_end = false;
    std::optional<std::string> cancel_at;
    int topup_credits = 0;
};

struct LogEntry {
    std::optional<std::string> plate;
    std::optional<std::string> state;
    int success = 0;
    std::optional<std::string> error;
    std::optional<double> duration_ms;
    std::optional<std::string> make;
    std::optional<std::string> model;
    std::optional<int> year;
    std::optional<std::string> client_ip;
    std::optional<std::string> request_id;
    std::optional<std::string> created_at;
};

struct LogsResult {
    std::vector<LogEntry> logs;
    int count = 0;
    int total = 0;
    int limit = 100;
    int offset = 0;
};

struct LogsOptions {
    int limit = 100;
    int offset = 0;
    std::optional<std::string> since;
    std::optional<std::string> until;
    std::optional<std::string> plate;
    std::optional<bool> success;
};

struct HealthStatus {
    std::string status = "unknown";
    std::optional<std::string> version;
};

struct ClientOptions {
    std::string base_url = "https://api.plateapi.com.au";
    long timeout_seconds = 30;
    int max_retries = 3;
    // Longest Retry-After (seconds) the SDK will sleep. Default 60; nullopt waits any length.
    std::optional<double> max_wait_seconds = 60.0;
};

}  // namespace plateapi
