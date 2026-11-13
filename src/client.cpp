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
static const std::set<std::string> VALID_VEHICLE_TYPES = {"car", "motorcycle"};
static const std::string USER_AGENT = std::string("plateapi-cpp/") + VERSION;
static const int MAX_CHANGES_LIMIT = 100;

static std::string url_encode(CURL* curl, const std::string& value) {
    char* encoded = curl_easy_escape(curl, value.c_str(),
                                     static_cast<int>(value.size()));
    if (!encoded) return value;
    std::string result(encoded);
    curl_free(encoded);
    return result;
}

static std::string to_upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return s;
}

static std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

static std::string trim(const std::string& s) {
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static bool starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

static double backoff_delay(int attempt) {
    static thread_local std::mt19937 rng(std::random_device{}());
    std::uniform_real_distribution<double> jitter(0.0, 0.5);
    return 1.0 * std::pow(2.0, attempt) + jitter(rng);
}

static void sleep_seconds(double seconds) {
    if (seconds > 0)
        std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

static std::optional<double> parse_retry_after(const std::string& raw) {
    if (raw.empty()) return std::nullopt;
    try {
        double value = std::stod(raw);
        if (value < 0) return std::nullopt;
        return value;
    } catch (...) {
        return std::nullopt;
    }
}

template <typename T>
static std::optional<T> json_opt(const json& j, const std::string& key);

template <>
std::optional<std::string> json_opt<std::string>(const json& j,
                                                  const std::string& key) {
    if (j.is_object() && j.contains(key) && j[key].is_string())
        return j[key].get<std::string>();
    return std::nullopt;
}

template <>
std::optional<int> json_opt<int>(const json& j, const std::string& key) {
    if (j.is_object() && j.contains(key) && j[key].is_number())
        return j[key].get<int>();
    return std::nullopt;
}

template <>
std::optional<long long> json_opt<long long>(const json& j,
                                             const std::string& key) {
    if (j.is_object() && j.contains(key) && j[key].is_number_integer())
        return j[key].get<long long>();
    return std::nullopt;
}

template <>
std::optional<double> json_opt<double>(const json& j, const std::string& key) {
    if (j.is_object() && j.contains(key) && j[key].is_number())
        return j[key].get<double>();
    return std::nullopt;
}

template <>
std::optional<bool> json_opt<bool>(const json& j, const std::string& key) {
    if (j.is_object() && j.contains(key) && j[key].is_boolean())
        return j[key].get<bool>();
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
    v.vehicle_id = json_opt<long long>(j, "vehicle_id");
    return v;
}

static CascadeVehicle parse_cascade_vehicle(const json& j) {
    CascadeVehicle v;
    v.vehicle_id = json_opt<long long>(j, "vehicle_id");
    v.select_text = json_opt<std::string>(j, "select_text");
    v.description = json_opt<std::string>(j, "description");
    v.long_description = json_opt<std::string>(j, "long_description");
    v.raw = j.dump();
    return v;
}

static VehicleRecord parse_record(const json& j) {
    VehicleRecord r;
    r.vehicle_id = json_opt<long long>(j, "vehicle_id");
    r.vehicle_type = json_opt<std::string>(j, "vehicle_type");
    r.make = json_opt<std::string>(j, "make");
    r.model = json_opt<std::string>(j, "model");
    r.year_range = json_opt<std::string>(j, "year_range");
    r.lowest_year = json_opt<int>(j, "lowest_year");
    r.highest_year = json_opt<int>(j, "highest_year");
    if (j.is_object() && j.contains("years") && j["years"].is_array()) {
        for (const auto& y : j["years"])
            if (y.is_number()) r.years.push_back(y.get<int>());
    }
    r.description = json_opt<std::string>(j, "description");
    r.long_description = json_opt<std::string>(j, "long_description");
    r.series = json_opt<std::string>(j, "series");
    r.engine = json_opt<std::string>(j, "engine");
    r.variant = json_opt<std::string>(j, "variant");
    r.body = json_opt<std::string>(j, "body");
    r.body_size = json_opt<std::string>(j, "body_size");
    r.doors = json_opt<int>(j, "doors");
    r.drive = json_opt<std::string>(j, "drive");
    r.transmission = json_opt<std::string>(j, "transmission");
    r.detail = json_opt<std::string>(j, "detail");
    r.raw = j.is_null() ? "{}" : j.dump();
    return r;
}

static VehicleChange parse_change(const json& j) {
    VehicleChange c;
    c.vehicle_id = json_opt<long long>(j, "vehicle_id");
    c.change = json_opt<std::string>(j, "change");
    c.changed_at = json_opt<std::string>(j, "changed_at");
    if (j.is_object() && j.contains("new_years") && j["new_years"].is_array()) {
        for (const auto& y : j["new_years"])
            if (y.is_number()) c.new_years.push_back(y.get<int>());
    }
    c.merged_into = json_opt<long long>(j, "merged_into");
    c.vehicle_type = json_opt<std::string>(j, "vehicle_type");
    c.make = json_opt<std::string>(j, "make");
    c.model = json_opt<std::string>(j, "model");
    c.year_range = json_opt<std::string>(j, "year_range");
    c.detail = json_opt<std::string>(j, "detail");
    c.raw = j.dump();
    return c;
}

static VehicleChangesResult parse_changes(const json& body) {
    VehicleChangesResult r;
    if (body.is_object() && body.contains("changes") && body["changes"].is_array()) {
        for (const auto& c : body["changes"])
            if (c.is_object()) r.changes.push_back(parse_change(c));
    }
    r.success = json_opt<bool>(body, "success").value_or(false);
    r.since = json_opt<std::string>(body, "since");
    r.until = json_opt<std::string>(body, "until");
    r.type = json_opt<std::string>(body, "type");
    r.count = json_opt<int>(body, "count").value_or(static_cast<int>(r.changes.size()));
    r.has_more = json_opt<bool>(body, "has_more").value_or(false);
    r.next_cursor = json_opt<std::string>(body, "next_cursor");
    r.duration_ms = json_opt<double>(body, "duration_ms");
    return r;
}

static std::optional<int> header_int(const std::string& raw) {
    if (raw.empty() || raw == "unlimited") return std::nullopt;
    try {
        return std::stoi(raw);
    } catch (...) {
        return std::nullopt;
    }
}

static std::optional<long long> header_llong(const std::string& raw) {
    if (raw.empty() || raw == "unlimited") return std::nullopt;
    try {
        return std::stoll(raw);
    } catch (...) {
        return std::nullopt;
    }
}

struct HttpResponse {
    long status_code = 0;
    std::string body;
    std::string header_ratelimit_limit;
    std::string header_ratelimit_remaining;
    std::string header_ratelimit_plan;
    std::string header_topup_remaining;
    std::string header_retry_after;
    std::string header_request_id;

    RateLimit rate_limit() const {
        RateLimit rl;
        rl.limit = header_int(header_ratelimit_limit);
        rl.remaining = header_int(header_ratelimit_remaining);
        if (!header_ratelimit_plan.empty()) rl.plan = header_ratelimit_plan;
        rl.topup_remaining = header_llong(header_topup_remaining);
        return rl;
    }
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

    std::string name = to_lower(line.substr(0, colon));
    std::string value = trim(line.substr(colon + 1));

    if (name == "x-ratelimit-limit")
        resp->header_ratelimit_limit = value;
    else if (name == "x-ratelimit-remaining")
        resp->header_ratelimit_remaining = value;
    else if (name == "x-ratelimit-plan")
        resp->header_ratelimit_plan = value;
    else if (name == "x-topup-remaining")
        resp->header_topup_remaining = value;
    else if (name == "retry-after")
        resp->header_retry_after = value;
    else if (name == "x-request-id")
        resp->header_request_id = value;

    return total;
}

static json parse_json(const std::string& text) {
    try {
        return json::parse(text);
    } catch (...) {
        return json();
    }
}

static std::string error_message(const json& body, long status) {
    for (const char* key : {"detail", "error"}) {
        auto value = json_opt<std::string>(body, key);
        if (value && !value->empty()) return *value;
    }
    return "Request failed (HTTP " + std::to_string(status) + ")";
}

static bool is_quota_exceeded(const json& body) {
    if (json_opt<std::string>(body, "code") == std::optional<std::string>("quota_exceeded"))
        return true;
    auto detail = json_opt<std::string>(body, "detail");
    return detail && starts_with(to_lower(*detail), "monthly quota exceeded");
}

struct PlateAPI::Impl {
    std::string api_key;
    std::string base_url;
    long timeout_seconds;
    int max_retries;
    std::optional<double> max_wait;
    CURL* curl;

    Impl(const std::string& key, const ClientOptions& opts)
        : api_key(key),
          base_url(opts.base_url),
          timeout_seconds(opts.timeout_seconds),
          max_retries(opts.max_retries),
          max_wait(opts.max_wait_seconds),
          curl(nullptr) {
        if (key.empty()) throw std::invalid_argument("api_key must be a non-empty string");
        while (!base_url.empty() && base_url.back() == '/')
            base_url.pop_back();
        curl = curl_easy_init();
        if (!curl) throw PlateAPIError("Failed to initialize libcurl");
    }

    ~Impl() {
        if (curl) curl_easy_cleanup(curl);
    }

    bool can_wait(double seconds) const {
        return !max_wait.has_value() || seconds <= *max_wait;
    }

    HttpResponse request(const std::string& path,
                         const std::vector<std::pair<std::string, std::string>>& params = {},
                         bool include_auth = true,
                         std::optional<int> retries_override = std::nullopt) {
        std::string url = base_url + path;
        if (!params.empty()) {
            url += "?";
            for (size_t i = 0; i < params.size(); ++i) {
                if (i > 0) url += "&";
                url += url_encode(curl, params[i].first) + "=" +
                       url_encode(curl, params[i].second);
            }
        }
        const int retries = retries_override.value_or(max_retries);

        for (int attempt = 0;; ++attempt) {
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
            curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT.c_str());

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
                std::string message = res == CURLE_OPERATION_TIMEDOUT
                    ? std::string("Request timed out")
                    : std::string("Connection failed: ") + curl_easy_strerror(res);
                if (attempt < retries) {
                    sleep_seconds(backoff_delay(attempt));
                    continue;
                }
                throw PlateAPIError(message);
            }

            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
            resp.body = std::move(body_buf);

            if (resp.status_code < 400) return resp;

            const json body = parse_json(resp.body);
            const std::string message = error_message(body, resp.status_code);
            const std::optional<std::string> code = json_opt<std::string>(body, "code");
            std::optional<std::string> request_id = json_opt<std::string>(body, "request_id");
            if (!request_id && !resp.header_request_id.empty())
                request_id = resp.header_request_id;
            const std::optional<double> retry_after = parse_retry_after(resp.header_retry_after);
            const int status = static_cast<int>(resp.status_code);

            if (status == 429) {
                if (is_quota_exceeded(body))
                    throw QuotaExceededError(message, retry_after, request_id);
                const double wait = retry_after ? *retry_after : backoff_delay(attempt);
                if (attempt < retries && can_wait(wait)) {
                    sleep_seconds(wait);
                    continue;
                }
                throw RateLimitError(message, retry_after, request_id, code);
            }

            if (status >= 500) {
                const double wait = retry_after ? *retry_after : backoff_delay(attempt);
                if (attempt < retries && can_wait(wait)) {
                    sleep_seconds(wait);
                    continue;
                }
                throw ServerError(message, status, retry_after, code, request_id);
            }

            switch (status) {
                case 400:
                    throw BadRequestError(message, request_id, code);
                case 401:
                    throw AuthenticationError(message, request_id, code);
                case 403:
                    throw PermissionDeniedError(message, request_id, code);
                case 404:
                    throw NotFoundError(message, request_id, code.value_or("not_found"));
                default:
                    throw PlateAPIError(message, status, code, request_id);
            }
        }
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

    HttpResponse resp;
    json body;
    for (int attempt = 0;; ++attempt) {
        resp = impl_->request("/api/v1/lookup", params);
        body = parse_json(resp.body);
        // internal_error is a 200 that is not billed; one more try usually succeeds.
        if (body.is_object() && body.value("success", true) == false &&
            json_opt<std::string>(body, "code") == std::optional<std::string>("internal_error") &&
            attempt < impl_->max_retries) {
            sleep_seconds(backoff_delay(attempt));
            continue;
        }
        break;
    }
    if (!body.is_object()) body = json::object();

    LookupResult result;
    result.success = body.value("success", false);
    result.source = json_opt<std::string>(body, "source");
    result.duration_ms = json_opt<double>(body, "duration_ms");
    result.sandbox = body.value("sandbox", false);
    result.code = json_opt<std::string>(body, "code");
    result.error = json_opt<std::string>(body, "error");
    result.match = json_opt<std::string>(body, "match");
    result.request_id = json_opt<std::string>(body, "request_id");
    if (!result.request_id && !resp.header_request_id.empty())
        result.request_id = resp.header_request_id;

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

    result.rate_limit = resp.rate_limit();
    return result;
}

VehiclesResult PlateAPI::vehicles(const VehiclesOptions& options) {
    std::vector<std::pair<std::string, std::string>> params;
    if (options.vehicle_type.has_value()) {
        if (VALID_VEHICLE_TYPES.find(*options.vehicle_type) == VALID_VEHICLE_TYPES.end()) {
            throw std::invalid_argument("Invalid vehicle_type '" + *options.vehicle_type +
                                        "'. Must be one of: car, motorcycle");
        }
        params.emplace_back("type", *options.vehicle_type);
    }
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

    auto resp = impl_->request("/api/v1/vehicles", params);
    json body = parse_json(resp.body);
    if (!body.is_object()) body = json::object();

    VehiclesResult result;
    result.success = body.value("success", false);
    result.total = body.value("total", 0);
    result.duration_ms = json_opt<double>(body, "duration_ms");

    if (body.contains("data") && body["data"].is_array() &&
        !body["data"].empty() && body["data"][0].is_object()) {
        const auto& first = body["data"][0];
        result.type = json_opt<std::string>(first, "type");
        if (first.contains("data") && first["data"].is_array()) {
            for (const auto& item : first["data"]) {
                if (item.is_string()) {
                    result.data.push_back(item.get<std::string>());
                } else {
                    result.data.push_back(item.dump());
                    if (item.is_object())
                        result.vehicles.push_back(parse_cascade_vehicle(item));
                }
            }
        }
    }

    return result;
}

VehicleRecord PlateAPI::vehicle_by_id(long long vehicle_id) {
    if (vehicle_id < 0)
        throw std::invalid_argument("vehicle_id must be a non-negative integer");
    auto resp = impl_->request("/api/v1/vehicles/" + std::to_string(vehicle_id));
    json body = parse_json(resp.body);
    json vehicle = body.is_object() && body.contains("vehicle") ? body["vehicle"] : json();
    return parse_record(vehicle);
}

void PlateAPI::walk_vehicles(const std::string& make, const std::string& model,
                             const WalkOptions& options,
                             const std::function<bool(const WalkedVehicle&)>& fn) {
    if (trim(make).empty()) throw std::invalid_argument("make must be a non-empty string");
    if (trim(model).empty()) throw std::invalid_argument("model must be a non-empty string");
    if (options.year_from && options.year_to && *options.year_from > *options.year_to)
        throw std::invalid_argument("year_from must not be greater than year_to");
    if (options.delay_ms < 0) throw std::invalid_argument("delay_ms must not be negative");
    if (options.vehicle_type &&
        VALID_VEHICLE_TYPES.find(*options.vehicle_type) == VALID_VEHICLE_TYPES.end())
        throw std::invalid_argument("Invalid vehicle_type '" + *options.vehicle_type +
                                    "'. Must be one of: car, motorcycle");
    if (!fn) throw std::invalid_argument("fn must not be empty");

    std::set<WalkKey> local_seen;
    std::set<WalkKey>& seen = options.known ? *options.known : local_seen;
    const std::string needle = options.engine_contains ? to_upper(*options.engine_contains) : "";
    const std::string vehicle_type = options.vehicle_type.value_or("car");

    auto fetch = [this, &options](VehiclesOptions o) {
        o.vehicle_type = options.vehicle_type;
        VehiclesResult r = vehicles(o);
        if (options.delay_ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(options.delay_ms));
        return r;
    };

    std::vector<std::string> models;
    if (options.trims) {
        VehiclesOptions mo;
        mo.make = make;
        for (const auto& m : fetch(mo).data)
            if (m == model || starts_with(m, model + " ")) models.push_back(m);
    } else {
        models.push_back(model);
    }

    for (const auto& model_name : models) {
        VehiclesOptions yo;
        yo.make = make;
        yo.model = model_name;
        for (const auto& year_text : fetch(yo).data) {
            int year = 0;
            try {
                size_t idx = 0;
                year = std::stoi(year_text, &idx);
                if (idx != year_text.size()) continue;
            } catch (...) {
                continue;
            }
            if (options.year_from && year < *options.year_from) continue;
            if (options.year_to && year > *options.year_to) continue;

            VehiclesOptions so = yo;
            so.year = year;
            for (const auto& series : fetch(so).data) {
                VehiclesOptions eo = so;
                eo.series = series;
                for (const auto& engine : fetch(eo).data) {
                    if (!needle.empty() && to_upper(engine).find(needle) == std::string::npos)
                        continue;
                    VehiclesOptions vo = eo;
                    vo.engine = engine;
                    for (const auto& variant : fetch(vo).data) {
                        VehiclesOptions ro = vo;
                        ro.variant = variant;
                        for (const auto& record : fetch(ro).vehicles) {
                            if (!record.vehicle_id) continue;
                            WalkKey key{*record.vehicle_id, options.per_year ? year : 0};
                            if (!seen.insert(key).second) continue;
                            WalkedVehicle v;
                            v.vehicle_id = *record.vehicle_id;
                            v.make = make;
                            v.model = model_name;
                            v.year = year;
                            v.series = series;
                            v.engine = engine;
                            v.variant = record.select_text.value_or(variant);
                            v.description = record.description;
                            v.long_description = record.long_description;
                            v.vehicle_type = vehicle_type;
                            v.raw = record;
                            if (!fn(v)) return;
                        }
                    }
                }
            }
        }
    }
}

std::vector<WalkedVehicle> PlateAPI::walk_vehicles(const std::string& make,
                                                   const std::string& model,
                                                   const WalkOptions& options) {
    std::vector<WalkedVehicle> out;
    walk_vehicles(make, model, options, [&out](const WalkedVehicle& v) {
        out.push_back(v);
        return true;
    });
    return out;
}

VehicleChangesResult PlateAPI::vehicle_changes(const VehicleChangesOptions& options) {
    if (!options.since && !options.cursor)
        throw std::invalid_argument("since is required unless cursor is given");
    if (options.vehicle_type &&
        VALID_VEHICLE_TYPES.find(*options.vehicle_type) == VALID_VEHICLE_TYPES.end())
        throw std::invalid_argument("Invalid vehicle_type '" + *options.vehicle_type +
                                    "'. Must be one of: car, motorcycle");
    if (options.limit && (*options.limit < 1 || *options.limit > MAX_CHANGES_LIMIT))
        throw std::invalid_argument("limit must be an integer from 1 to " +
                                    std::to_string(MAX_CHANGES_LIMIT));

    std::vector<std::pair<std::string, std::string>> params;
    if (options.since) params.emplace_back("since", *options.since);
    if (options.cursor) params.emplace_back("cursor", *options.cursor);
    if (options.vehicle_type) params.emplace_back("type", *options.vehicle_type);
    if (options.limit) params.emplace_back("limit", std::to_string(*options.limit));

    auto resp = impl_->request("/api/v1/vehicles/changes", params);
    return parse_changes(parse_json(resp.body));
}

VehicleChangesResult PlateAPI::all_vehicle_changes(const VehicleChangesOptions& options) {
    if (!options.since) throw std::invalid_argument("since is required");

    VehicleChangesOptions first = options;
    first.cursor.reset();
    VehicleChangesResult result = vehicle_changes(first);
    std::vector<VehicleChange> changes = std::move(result.changes);
    double total_ms = result.duration_ms.value_or(0.0);
    std::set<std::string> sent;

    while (result.has_more) {
        if (!result.next_cursor || result.next_cursor->empty())
            throw PlateAPIError("Changes feed said has_more but sent no next_cursor");
        if (!sent.insert(*result.next_cursor).second)
            throw PlateAPIError("Changes feed sent the same next_cursor twice");
        // Later pages send the cursor (which carries since) plus the same type and limit.
        VehicleChangesOptions next;
        next.vehicle_type = options.vehicle_type;
        next.cursor = result.next_cursor;
        next.limit = options.limit;
        result = vehicle_changes(next);
        for (auto& c : result.changes) changes.push_back(std::move(c));
        total_ms += result.duration_ms.value_or(0.0);
    }

    result.changes = std::move(changes);
    result.count = static_cast<int>(result.changes.size());
    result.has_more = false;
    result.next_cursor.reset();
    result.duration_ms = total_ms;
    return result;
}

Usage PlateAPI::usage() {
    auto resp = impl_->request("/api/v1/keys/usage");
    json body = parse_json(resp.body);
    if (!body.is_object()) body = json::object();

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

    auto resp = impl_->request("/api/v1/keys/logs", params);
    json body = parse_json(resp.body);
    if (!body.is_object()) body = json::object();

    LogsResult result;
    result.count = body.value("count", 0);
    result.total = body.value("total", 0);
    result.limit = body.value("limit", options.limit);
    result.offset = body.value("offset", options.offset);

    if (body.contains("logs") && body["logs"].is_array()) {
        for (const auto& entry : body["logs"]) {
            if (!entry.is_object()) continue;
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
    auto resp = impl_->request("/api/v1/health", {}, false, 0);
    json body = parse_json(resp.body);
    if (!body.is_object()) body = json::object();

    HealthStatus hs;
    hs.status = body.value("status", "unknown");
    hs.version = json_opt<std::string>(body, "version");
    return hs;
}

}  // namespace plateapi
