#pragma once

#include <cstdint>
#include <optional>
#include <string>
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
};

struct RateLimit {
    std::optional<int> limit;
    std::optional<int> remaining;
    std::optional<std::string> plan;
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
};

struct VehiclesResult {
    bool success = false;
    std::optional<std::string> type;
    std::vector<std::string> data;
    int total = 0;
    std::optional<double> duration_ms;
};

struct VehiclesOptions {
    std::optional<std::string> make;
    std::optional<std::string> model;
    std::optional<int> year;
    std::optional<std::string> series;
    std::optional<std::string> engine;
    std::optional<std::string> variant;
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
};

}  // namespace plateapi
