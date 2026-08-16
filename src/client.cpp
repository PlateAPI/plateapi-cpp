#include "plateapi/client.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <set>
#include <sstream>
#include <thread>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace plateapi {

static const std::set<std::string> VALID_STATES = {
    "NSW", "VIC", "QLD", "SA", "WA", "TAS", "NT", "ACT",
};

static std::string url_encode(CURL* curl, const std::string& value) {
    char* encoded = curl_easy_escape(curl, value.c_str(),
                                     static_cast<int>(value.size()));
    if (!encoded) return value;
    std::string result(encoded);
    curl_free(encoded);
    return result;
}

static std::string to_upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::toupper(c); });
    return s;
}

static std::string trim(const std::string& s) {
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static double backoff_delay(int attempt) {
    static thread_local std::mt19937 rng(std::random_device{}());
    std::uniform_real_distribution<double> jitter(0.0, 0.5);
    return 1.0 * std::pow(2.0, attempt) + jitter(rng);
}

template <typename T>
static std::optional<T> json_opt(const json& j, const std::string& key);

template <>
std::optional<std::string> json_opt<std::string>(const json& j,
                                                  const std::string& key) {
    if (j.contains(key) && !j[key].is_null()) return j[key].get<std::string>();
    return std::nullopt;
}

template <>
std::optional<int> json_opt<int>(const json& j, const std::string& key) {
    if (j.contains(key) && !j[key].is_null()) return j[key].get<int>();
    return std::nullopt;
}

template <>
std::optional<double> json_opt<double>(const json& j, const std::string& key) {
    if (j.contains(key) && !j[key].is_null()) return j[key].get<double>();
    return std::nullopt;
}

template <>
std::optional<bool> json_opt<bool>(const json& j, const std::string& key) {
    if (j.contains(key) && !j[key].is_null()) return j[key].get<bool>();
    return std::nullopt;
}

static Vehicle parse_vehicle(const json& j) {
    Vehicle v;
    v.make = json_opt<std::string>(j, "make");
    v.model = json_opt<std::string>(j, "model");
    v.year = json_opt<int>(j, "lowest_year");
    v.year_range = json_opt<std::string>(j, "year_range");
    v.lowest_year = json_opt<int>(j, "lowest_year");
    v.highest_year = json_opt<int>(j, "highest_year");
    v.body = json_opt<std::string>(j, "body");
    v.engine = json_opt<std::string>(j, "engine");
    v.series = json_opt<std::string>(j, "series");
    v.description = json_opt<std::string>(j, "description");
    v.detailed_description = json_opt<std::string>(j, "detailed_description");
    return v;
}

static RateLimit parse_rate_limit(const std::string& raw_limit,
                                   const std::string& raw_remaining,
                                   const std::string& raw_plan) {
    RateLimit rl;
    if (!raw_limit.empty() && raw_limit != "unlimited") {
        try {
            rl.limit = std::stoi(raw_limit);
        } catch (...) {}
    }
    if (!raw_remaining.empty() && raw_remaining != "unlimited") {
        try {
            rl.remaining = std::stoi(raw_remaining);
        } catch (...) {}
    }
    if (!raw_plan.empty()) rl.plan = raw_plan;
    return rl;
}

struct HttpResponse {
    long status_code = 0;
    std::string body;
    std::string header_ratelimit_limit;
    std::string header_ratelimit_remaining;
    std::string header_ratelimit_plan;
    std::string header_retry_after;
};

static size_t write_callback(char* ptr, size_t size, size_t nmemb,
                              void* userdata) {
    auto* buf = static_cast<std::string*>(userdata);
    size_t total = size * nmemb;
    buf->append(ptr, total);
    return total;
}

static size_t header_callback(char* buffer, size_t size, size_t nitems,
                               void* userdata) {
    auto* resp = static_cast<HttpResponse*>(userdata);
    size_t total = size * nitems;
    std::string line(buffer, total);

    auto colon = line.find(':');
    if (colon == std::string::npos) return total;

    std::string name = line.substr(0, colon);
    std::string value = trim(line.substr(colon + 1));

    std::string lower_name;
    lower_name.reserve(name.size());
    for (char c : name)
        lower_name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    if (lower_name == "x-ratelimit-limit")
        resp->header_ratelimit_limit = value;
    else if (lower_name == "x-ratelimit-remaining")
        resp->header_ratelimit_remaining = value;
    else if (lower_name == "x-ratelimit-plan")
        resp->header_ratelimit_plan = value;
    else if (lower_name == "retry-after")
        resp->header_retry_after = value;

    return total;
}

struct PlateAPI::Impl {
    std::string api_key;
    std::string base_url;
    long timeout_seconds;
    int max_retries;
    CURL* curl;

    Impl(const std::string& key, const ClientOptions& opts)
        : api_key(key),
          base_url(opts.base_url),
          timeout_seconds(opts.timeout_seconds),
          max_retries(opts.max_retries),
          curl(nullptr) {
        while (!base_url.empty() && base_url.back() == '/')
            base_url.pop_back();
        curl = curl_easy_init();
        if (!curl) throw PlateAPIError("Failed to initialize libcurl");
    }

    ~Impl() {
        if (curl) curl_easy_cleanup(curl);
    }

    HttpResponse request(const std::string& method, const std::string& path,
                         const std::vector<std::pair<std::string, std::string>>& params = {},
                         bool include_auth = true) {
        std::string url = base_url + path;
        if (!params.empty()) {
            url += "?";
            for (size_t i = 0; i < params.size(); ++i) {
                if (i > 0) url += "&";
                url += url_encode(curl, params[i].first) + "=" +
                       url_encode(curl, params[i].second);
            }
        }

        PlateAPIError last_error("Request failed");

        for (int attempt = 0; attempt <= max_retries; ++attempt) {
            curl_easy_reset(curl);

            HttpResponse resp;
            std::string body_buf;

            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body_buf);
            curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_callback);
            curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

            struct curl_slist* headers = nullptr;
            headers = curl_slist_append(headers, "Accept: application/json");
            if (include_auth) {
                std::string auth_header = "X-API-Key: " + api_key;
                headers = curl_slist_append(headers, auth_header.c_str());
            }
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

            CURLcode res = curl_easy_perform(curl);
            curl_slist_free_all(headers);

            if (res != CURLE_OK) {
                if (res == CURLE_OPERATION_TIMEDOUT)
                    last_error = PlateAPIError("Request timed out");
                else
                    last_error = PlateAPIError(
                        std::string("Connection failed: ") +
                        curl_easy_strerror(res));

                if (attempt < max_retries) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(
                        static_cast<int>(backoff_delay(attempt) * 1000)));
                    continue;
                }
                throw last_error;
            }

            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
            resp.body = std::move(body_buf);

            if (resp.status_code == 401) {
                throw AuthenticationError();
            }

            if (resp.status_code == 429) {
                json body;
                try { body = json::parse(resp.body); } catch (...) {}
                std::string code_str;
                if (body.contains("code") && body["code"].is_string())
                    code_str = body["code"].get<std::string>();

                if (code_str == "quota_exceeded") {
                    throw QuotaExceededError();
                }

                if (attempt < max_retries) {
                    double wait = backoff_delay(attempt);
                    if (!resp.header_retry_after.empty()) {
                        try { wait = std::stod(resp.header_retry_after); }
                        catch (...) {}
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(
                        static_cast<int>(wait * 1000)));
                    continue;
                }

                std::optional<double> retry_after;
                if (!resp.header_retry_after.empty()) {
                    try { retry_after = std::stod(resp.header_retry_after); }
                    catch (...) {}
                }
                throw RateLimitError("Rate limit exceeded", retry_after);
            }

            if (resp.status_code >= 500) {
                if (attempt < max_retries) {
                    double wait = backoff_delay(attempt);
                    if (!resp.header_retry_after.empty()) {
                        try { wait = std::stod(resp.header_retry_after); }
                        catch (...) {}
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(
                        static_cast<int>(wait * 1000)));
                    continue;
                }

                std::optional<double> retry_after;
                if (!resp.header_retry_after.empty()) {
                    try { retry_after = std::stod(resp.header_retry_after); }
                    catch (...) {}
                }
                throw ServerError(
                    "Server error (" + std::to_string(resp.status_code) + ")",
                    static_cast<int>(resp.status_code), retry_after);
            }

            if (resp.status_code >= 400) {
                std::string message = "Request failed";
                try {
                    auto body = json::parse(resp.body);
                    if (body.contains("detail") && body["detail"].is_string())
                        message = body["detail"].get<std::string>();
                    else if (body.contains("error") && body["error"].is_string())
                        message = body["error"].get<std::string>();
                } catch (...) {}
                throw PlateAPIError(message,
                                    static_cast<int>(resp.status_code));
            }

            return resp;
        }

        throw last_error;
    }
};

PlateAPI::PlateAPI(const std::string& api_key, const ClientOptions& options)
    : impl_(std::make_unique<Impl>(api_key, options)) {}

PlateAPI::~PlateAPI() = default;
PlateAPI::PlateAPI(PlateAPI&&) noexcept = default;
PlateAPI& PlateAPI::operator=(PlateAPI&&) noexcept = default;

LookupResult PlateAPI::lookup(const std::string& plate,
                               const std::string& state, bool detailed) {
    std::string s = to_upper(trim(state));
    std::string p = to_upper(trim(plate));

    if (VALID_STATES.find(s) == VALID_STATES.end()) {
        throw std::invalid_argument(
            "Invalid state '" + s +
            "'. Must be one of: ACT, NSW, NT, QLD, SA, TAS, VIC, WA");
    }
    if (p.empty()) {
        throw std::invalid_argument("Plate cannot be empty");
    }

    std::vector<std::pair<std::string, std::string>> params = {
        {"plate", p}, {"state", s}};
    if (detailed) params.emplace_back("detailed", "true");

    auto resp = impl_->request("GET", "/api/v1/lookup", params);
    auto body = json::parse(resp.body);

    LookupResult result;
    result.success = body.value("success", false);
    result.source = json_opt<std::string>(body, "source");
    result.duration_ms = json_opt<double>(body, "duration_ms");
    result.sandbox = body.value("sandbox", false);
    result.code = json_opt<std::string>(body, "code");
    result.error = json_opt<std::string>(body, "error");
    result.request_id = json_opt<std::string>(body, "request_id");

    if (body.contains("vehicle") && body["vehicle"].is_object()) {
        result.vehicle = parse_vehicle(body["vehicle"]);
    }

    if (body.contains("alternatives") && body["alternatives"].is_array()) {
        for (const auto& alt : body["alternatives"]) {
            if (alt.is_object()) {
                result.alternatives.push_back(parse_vehicle(alt));
            }
        }
    }

    result.rate_limit = parse_rate_limit(resp.header_ratelimit_limit,
                                          resp.header_ratelimit_remaining,
                                          resp.header_ratelimit_plan);
    return result;
}

VehiclesResult PlateAPI::vehicles(const VehiclesOptions& options) {
    std::vector<std::pair<std::string, std::string>> params;
    if (options.make.has_value()) params.emplace_back("make", *options.make);
    if (options.model.has_value()) params.emplace_back("model", *options.model);
    if (options.year.has_value())
        params.emplace_back("year", std::to_string(*options.year));
    if (options.series.has_value())
        params.emplace_back("series", *options.series);
    if (options.engine.has_value())
        params.emplace_back("engine", *options.engine);
    if (options.variant.has_value())
        params.emplace_back("variant", *options.variant);

    auto resp = impl_->request("GET", "/api/v1/vehicles", params);
    auto body = json::parse(resp.body);

    VehiclesResult result;
    result.success = body.value("success", false);
    result.total = body.value("total", 0);
    result.duration_ms = json_opt<double>(body, "duration_ms");

    if (body.contains("data") && body["data"].is_array() &&
        !body["data"].empty()) {
        const auto& first = body["data"][0];
        result.type = json_opt<std::string>(first, "type");
        if (first.contains("data") && first["data"].is_array()) {
            for (const auto& item : first["data"]) {
                if (item.is_string())
                    result.data.push_back(item.get<std::string>());
                else
                    result.data.push_back(item.dump());
            }
        }
    }

    return result;
}

Usage PlateAPI::usage() {
    auto resp = impl_->request("GET", "/api/v1/keys/usage");
    auto body = json::parse(resp.body);

    Usage u;
    u.email = json_opt<std::string>(body, "email");
    u.plan = json_opt<std::string>(body, "plan");
    u.monthly_limit = body.value("monthly_limit", 0);
    u.used_this_month = body.value("used_this_month", 0);
    u.remaining = body.value("remaining", 0);
    u.percent_used = json_opt<double>(body, "percent_used");
    u.rate_limit_per_min = body.value("rate_limit_per_min", 0);
    u.last_lookup_at = json_opt<std::string>(body, "last_lookup_at");
    u.period_start = json_opt<std::string>(body, "period_start");
    u.period_end = json_opt<std::string>(body, "period_end");
    u.days_remaining = json_opt<int>(body, "days_remaining");
    u.cancel_at_period_end = body.value("cancel_at_period_end", false);
    u.cancel_at = json_opt<std::string>(body, "cancel_at");
    u.topup_credits = body.value("topup_credits", 0);
    return u;
}

LogsResult PlateAPI::logs(const LogsOptions& options) {
    std::vector<std::pair<std::string, std::string>> params = {
        {"limit", std::to_string(options.limit)},
        {"offset", std::to_string(options.offset)},
    };
    if (options.since.has_value()) params.emplace_back("since", *options.since);
    if (options.until.has_value()) params.emplace_back("until", *options.until);
    if (options.plate.has_value()) params.emplace_back("plate", *options.plate);
    if (options.success.has_value())
        params.emplace_back("success", *options.success ? "true" : "false");

    auto resp = impl_->request("GET", "/api/v1/keys/logs", params);
    auto body = json::parse(resp.body);

    LogsResult result;
    result.count = body.value("count", 0);
    result.total = body.value("total", 0);
    result.limit = body.value("limit", options.limit);
    result.offset = body.value("offset", options.offset);

    if (body.contains("logs") && body["logs"].is_array()) {
        for (const auto& entry : body["logs"]) {
            LogEntry e;
            e.plate = json_opt<std::string>(entry, "plate");
            e.state = json_opt<std::string>(entry, "state");
            e.success = entry.value("success", 0);
            e.error = json_opt<std::string>(entry, "error");
            e.duration_ms = json_opt<double>(entry, "duration_ms");
            e.make = json_opt<std::string>(entry, "make");
            e.model = json_opt<std::string>(entry, "model");
            e.year = json_opt<int>(entry, "year");
            e.client_ip = json_opt<std::string>(entry, "client_ip");
            e.request_id = json_opt<std::string>(entry, "request_id");
            e.created_at = json_opt<std::string>(entry, "created_at");
            result.logs.push_back(std::move(e));
        }
    }

    return result;
}

HealthStatus PlateAPI::health() {
    auto resp = impl_->request("GET", "/api/v1/health", {}, false);
    auto body = json::parse(resp.body);

    HealthStatus hs;
    hs.status = body.value("status", "unknown");
    hs.version = json_opt<std::string>(body, "version");
    return hs;
}

}  // namespace plateapi
