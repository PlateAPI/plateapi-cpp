// Offline tests against a tiny in-process HTTP server (POSIX sockets, no framework).

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>
#include <plateapi/client.hpp>
#include <curl/curl.h>

using json = nlohmann::json;
using namespace plateapi;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond \
                      << "\n";                                                   \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                                 \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!((a) == (b))) {                                                           \
            ++g_failures;                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK_EQ failed: " #a " == " #b \
                      << " (got " << (a) << ")\n";                                     \
        }                                                                              \
    } while (0)

#define CHECK_THROWS(expr, Type)                                                        \
    do {                                                                                \
        ++g_checks;                                                                     \
        bool caught_ = false;                                                           \
        try {                                                                           \
            expr;                                                                       \
        } catch (const Type&) {                                                         \
            caught_ = true;                                                             \
        } catch (const std::exception& e_) {                                            \
            std::cerr << __FILE__ << ":" << __LINE__ << ": wrong exception: " << e_.what() \
                      << "\n";                                                          \
        }                                                                               \
        if (!caught_) {                                                                 \
            ++g_failures;                                                               \
            std::cerr << __FILE__ << ":" << __LINE__ << ": expected " #Type " from " #expr \
                      << "\n";                                                          \
        }                                                                               \
    } while (0)

// ---- fake server ----

struct FakeResponse {
    int status = 200;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    bool drop = false;
};

struct Call {
    std::string path;
    std::map<std::string, std::string> params;
    std::map<std::string, std::string> headers;
    bool has_param(const std::string& name) const { return params.count(name) > 0; }
    std::string param(const std::string& name) const {
        auto it = params.find(name);
        return it == params.end() ? std::string("<none>") : it->second;
    }
    bool has_header(const std::string& name) const { return headers.count(name) > 0; }
    std::string header(const std::string& name) const {
        auto it = headers.find(name);
        return it == headers.end() ? std::string("<none>") : it->second;
    }
};

static FakeResponse res(int status, const json& body,
                        std::vector<std::pair<std::string, std::string>> headers = {}) {
    FakeResponse r;
    r.status = status;
    r.headers = std::move(headers);
    r.body = body.is_null() ? std::string("<html>bad gateway</html>") : body.dump();
    return r;
}

static FakeResponse ok(const json& body, std::vector<std::pair<std::string, std::string>> headers = {}) {
    return res(200, body, std::move(headers));
}

static FakeResponse drop_connection() {
    FakeResponse r;
    r.drop = true;
    return r;
}

static FakeResponse level(const std::string& name, const json& items) {
    return ok(json{{"success", true}, {"data", json::array({json{{"type", name}, {"data", items}}})},
                   {"total", items.size()}, {"duration_ms", 1.0}});
}

static std::string percent_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            out.push_back(static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

class FakeServer {
public:
    explicit FakeServer(std::vector<FakeResponse> responses)
        : queue_(responses.begin(), responses.end()) {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        listen(fd_, 16);
        socklen_t len = sizeof(addr);
        getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this] { loop(); });
    }

    ~FakeServer() {
        shutdown(fd_, SHUT_RDWR);
        close(fd_);
        if (thread_.joinable()) thread_.join();
    }

    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_); }

    std::vector<Call> calls() {
        std::lock_guard<std::mutex> lock(mu_);
        return calls_;
    }

private:
    void loop() {
        for (;;) {
            int client = accept(fd_, nullptr, nullptr);
            if (client < 0) return;
            handle(client);
        }
    }

    void handle(int client) {
        std::string buf;
        char tmp[4096];
        for (;;) {
            ssize_t n = read(client, tmp, sizeof(tmp));
            if (n <= 0) break;
            buf.append(tmp, static_cast<size_t>(n));
            if (buf.find("\r\n\r\n") != std::string::npos) break;
        }

        Call call;
        size_t line_end = buf.find("\r\n");
        std::string request_line = buf.substr(0, line_end);
        size_t sp1 = request_line.find(' ');
        size_t sp2 = request_line.find(' ', sp1 + 1);
        std::string target = request_line.substr(sp1 + 1, sp2 - sp1 - 1);
        size_t q = target.find('?');
        call.path = target.substr(0, q);
        if (q != std::string::npos) {
            std::string query = target.substr(q + 1);
            size_t pos = 0;
            while (pos <= query.size()) {
                size_t amp = query.find('&', pos);
                std::string kv = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
                if (!kv.empty()) {
                    size_t eq = kv.find('=');
                    std::string k = percent_decode(kv.substr(0, eq));
                    std::string v = eq == std::string::npos ? "" : percent_decode(kv.substr(eq + 1));
                    call.params[k] = v;
                }
                if (amp == std::string::npos) break;
                pos = amp + 1;
            }
        }
        size_t pos = line_end + 2;
        while (pos < buf.size()) {
            size_t end = buf.find("\r\n", pos);
            if (end == std::string::npos || end == pos) break;
            std::string line = buf.substr(pos, end - pos);
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string name = lower(line.substr(0, colon));
                std::string value = line.substr(colon + 1);
                while (!value.empty() && value.front() == ' ') value.erase(value.begin());
                call.headers[name] = value;
            }
            pos = end + 2;
        }

        FakeResponse response;
        {
            std::lock_guard<std::mutex> lock(mu_);
            calls_.push_back(call);
            if (queue_.empty()) {
                response = res(599, json{{"detail", "unexpected request"}});
            } else {
                response = queue_.front();
                queue_.pop_front();
            }
        }
        if (response.drop) {
            close(client);
            return;
        }
        std::string out = "HTTP/1.1 " + std::to_string(response.status) + " X\r\n";
        out += "Content-Type: application/json\r\nContent-Length: " +
               std::to_string(response.body.size()) + "\r\nConnection: close\r\n";
        for (const auto& h : response.headers) out += h.first + ": " + h.second + "\r\n";
        out += "\r\n" + response.body;
        size_t written = 0;
        while (written < out.size()) {
            ssize_t n = write(client, out.data() + written, out.size() - written);
            if (n <= 0) break;
            written += static_cast<size_t>(n);
        }
        close(client);
    }

    int fd_ = -1;
    int port_ = 0;
    std::thread thread_;
    std::mutex mu_;
    std::deque<FakeResponse> queue_;
    std::vector<Call> calls_;
};

static PlateAPI make_client(const FakeServer& srv, int max_retries = 3,
                            std::optional<double> max_wait = 60.0) {
    ClientOptions opts;
    opts.base_url = srv.url();
    opts.timeout_seconds = 5;
    opts.max_retries = max_retries;
    opts.max_wait_seconds = max_wait;
    return PlateAPI("pk_live_test", opts);
}

static const json HILUX = {
    {"year_range", "2015-2020"}, {"lowest_year", 2015}, {"highest_year", 2020}, {"make", "TOYOTA"},
    {"model", "HILUX"}, {"description", "15~20 TOYOTA HILUX 2.8L DIESEL"}, {"body", "UTE"},
    {"engine", "2.8L"}, {"vehicle_id", 1380801}};

static json corolla(json id) {
    return json{{"year_range", "2003-2006"}, {"lowest_year", 2003}, {"highest_year", 2006},
                {"make", "TOYOTA"}, {"model", "COROLLA"}, {"description", "03~06 TOYOTA COROLLA 1.8L PETROL"},
                {"body", "HATCHBACK"}, {"engine", "1.8L"}, {"vehicle_id", std::move(id)}};
}

static const json RECORD = {
    {"vehicle_id", 1380801}, {"vehicle_type", "car"}, {"make", "TOYOTA"}, {"model", "HILUX SR"},
    {"year_range", "2015-2020"}, {"lowest_year", 2015}, {"highest_year", 2020},
    {"years", {2015, 2016, 2017, 2018, 2019, 2020}},
    {"description", "15~20 TOYOTA HILUX 2.8L DIESEL"}, {"long_description", "TOYOTA HILUX 10/2015~04/2020"},
    {"series", "GUN126R -GUN126"}, {"engine", "2.8L,  DIE 1GDFTV I4 16v DOHC I/C Turbo CRD {130kW}"},
    {"variant", "SR,  4D Ute -, 4WD MR0KA3CD  [THAILAND], AT/MT"}, {"body", "UTE"}, {"body_size", nullptr},
    {"doors", 4}, {"drive", "4WD"}, {"transmission", "AT/MT"}, {"detail", "full"}};

static json found() { return json{{"success", true}, {"vehicle", HILUX}}; }

// ---- lookup ----

static void test_exact_lookup() {
    FakeServer srv({ok(json{{"success", true}, {"vehicle", HILUX}, {"alternatives", json::array()},
                            {"match", "exact"}, {"source", "plateapi"}, {"duration_ms", 1509.9},
                            {"request_id", "req_abc"}},
                       {{"X-RateLimit-Limit", "600"}, {"X-RateLimit-Remaining", "599"}, {"X-RateLimit-Plan", "starter"}})});
    auto c = make_client(srv);
    auto r = c.lookup("abc 123", "vic");
    auto call = srv.calls().at(0);
    CHECK_EQ(call.path, "/api/v1/lookup");
    CHECK_EQ(call.param("plate"), "ABC 123");
    CHECK_EQ(call.param("state"), "VIC");
    CHECK_EQ(call.header("x-api-key"), "pk_live_test");
    CHECK_EQ(call.header("user-agent"), std::string("plateapi-cpp/") + VERSION);
    CHECK(r.success);
    CHECK_EQ(r.match.value_or(""), "exact");
    CHECK_EQ(r.vehicle->vehicle_id.value_or(0), 1380801);
    CHECK_EQ(r.vehicle->year.value_or(0), 2015);
    CHECK(r.candidate_ids() == std::vector<long long>{1380801});
    CHECK_EQ(r.request_id.value_or(""), "req_abc");
    CHECK_EQ(r.rate_limit.limit.value_or(0), 600);
    CHECK_EQ(r.rate_limit.remaining.value_or(0), 599);
    CHECK_EQ(r.rate_limit.plan.value_or(""), "starter");
    CHECK(!r.rate_limit.topup_remaining.has_value());
}

static void test_multiple_ambiguous_not_found() {
    FakeServer srv({
        ok(json{{"success", true}, {"vehicle", corolla(5152708)}, {"match", "multiple"},
                {"alternatives", json::array({corolla(1857621), corolla(5152708)})}}),
        ok(json{{"success", true}, {"vehicle", corolla(nullptr)}, {"match", "ambiguous"},
                {"alternatives", json::array({corolla(5152708), HILUX})}}),
        ok(json{{"success", false}, {"vehicle", nullptr}, {"code", "not_found"}, {"error", "No vehicle found"}, {"request_id", "req_nf"}}),
    });
    auto c = make_client(srv);
    auto r = c.lookup("ABC123", "VIC");
    CHECK(r.candidate_ids() == (std::vector<long long>{5152708, 1857621}));
    r = c.lookup("ABC123", "VIC");
    CHECK_EQ(r.match.value_or(""), "ambiguous");
    CHECK(!r.vehicle->vehicle_id.has_value());
    CHECK(r.candidate_ids() == (std::vector<long long>{5152708, 1380801}));
    r = c.lookup("ZZZ999", "NSW");
    CHECK(!r.success);
    CHECK_EQ(r.code.value_or(""), "not_found");
    CHECK(!r.vehicle.has_value());
    CHECK(r.candidate_ids().empty());
    CHECK(!r.match.has_value());
    CHECK_EQ(r.request_id.value_or(""), "req_nf");
}

static void test_sandbox_headers_and_internal_error() {
    FakeServer srv({
        ok(json{{"success", true}, {"vehicle", HILUX}, {"sandbox", true}}, {{"X-Request-ID", "req_hdr"}, {"X-Topup-Remaining", "17"}}),
        ok(found(), {{"X-RateLimit-Limit", "unlimited"}}),
        ok(json{{"success", false}, {"vehicle", nullptr}, {"code", "internal_error"}, {"error", "Internal error"}}),
        ok(found()),
    });
    auto c = make_client(srv, 1);
    auto r = c.lookup("TEST123", "VIC", true);
    CHECK_EQ(srv.calls().at(0).param("detailed"), "true");
    CHECK(r.sandbox);
    CHECK_EQ(r.request_id.value_or(""), "req_hdr");
    CHECK_EQ(r.rate_limit.topup_remaining.value_or(0), 17);
    r = c.lookup("ABC123", "VIC");
    CHECK(!r.rate_limit.limit.has_value());
    r = c.lookup("ABC123", "VIC");  // internal_error then found (one backoff sleep)
    CHECK(r.success);
    CHECK_EQ(srv.calls().size(), 4u);
}

static void test_lookup_validation() {
    FakeServer srv({});
    auto c = make_client(srv);
    CHECK_THROWS(c.lookup("ABC123", "XX"), std::invalid_argument);
    CHECK_THROWS(c.lookup("   ", "VIC"), std::invalid_argument);
    CHECK(srv.calls().empty());
    ClientOptions opts;
    CHECK_THROWS(PlateAPI("", opts), std::invalid_argument);
}

// ---- errors ----

template <typename Err>
static void check_mapping(int status, const json& body, const std::string& expected) {
    FakeServer srv({res(status, body, {{"X-Request-ID", "req_x"}})});
    auto c = make_client(srv);
    bool caught = false;
    try {
        c.lookup("ABC123", "VIC");
    } catch (const Err& e) {
        caught = true;
        CHECK_EQ(std::string(e.what()), expected);
        CHECK_EQ(e.status_code(), status);
        CHECK_EQ(e.request_id().value_or(""), "req_x");
    } catch (const std::exception& e) {
        std::cerr << "status " << status << ": wrong exception " << e.what() << "\n";
    }
    CHECK(caught);
    CHECK_EQ(srv.calls().size(), 1u);
}

static void test_error_mapping() {
    check_mapping<BadRequestError>(400, json{{"detail", "Invalid state. Use one of: ACT, NSW"}}, "Invalid state. Use one of: ACT, NSW");
    check_mapping<AuthenticationError>(401, json{{"detail", "API key has been deactivated"}}, "API key has been deactivated");
    check_mapping<AuthenticationError>(401, json(), "Request failed (HTTP 401)");
    check_mapping<PermissionDeniedError>(403, json{{"detail", "This API key is not allowed from your IP address."}}, "This API key is not allowed from your IP address.");
    check_mapping<NotFoundError>(404, json{{"success", false}, {"code", "not_found"}, {"error", "No vehicle with that vehicle_id."}}, "No vehicle with that vehicle_id.");
    check_mapping<PlateAPIError>(418, json{{"detail", "teapot"}}, "teapot");

    FakeServer srv({res(404, json{{"success", false}, {"code", "not_found"}, {"error", "No vehicle with that vehicle_id."}})});
    auto c = make_client(srv);
    try {
        c.vehicle_by_id(1);
        CHECK(false);
    } catch (const NotFoundError& e) {
        CHECK_EQ(e.code().value_or(""), "not_found");
    }
}

static void test_rate_limits_and_quota() {
    {
        FakeServer srv({res(429, json{{"detail", "Per-minute rate limit exceeded (10/min on starter plan). Slow down."}}, {{"Retry-After", "0"}}), ok(found())});
        auto c = make_client(srv);
        CHECK(c.lookup("ABC123", "VIC").success);
        CHECK_EQ(srv.calls().size(), 2u);
    }
    {
        FakeServer srv({res(429, json{{"detail", "Vehicle query rate limit exceeded. Try again later."}}, {{"Retry-After", "2"}})});
        auto c = make_client(srv, 3, 0.5);
        bool caught = false;
        try {
            VehiclesOptions o;
            o.make = "TOYOTA";
            c.vehicles(o);
        } catch (const QuotaExceededError&) {
            CHECK(false);
        } catch (const RateLimitError& e) {
            caught = true;
            CHECK_EQ(e.retry_after().value_or(0), 2.0);
            CHECK_EQ(std::string(e.what()), "Vehicle query rate limit exceeded. Try again later.");
        }
        CHECK(caught);
        CHECK_EQ(srv.calls().size(), 1u);
    }
    {
        FakeServer srv({res(429, json{{"detail", "slow down"}})});
        auto c = make_client(srv, 0);
        bool caught = false;
        try {
            c.lookup("ABC123", "VIC");
        } catch (const RateLimitError& e) {
            caught = true;
            CHECK(!e.retry_after().has_value());
        }
        CHECK(caught);
    }
    {
        FakeServer srv({res(429, json{{"detail", "Monthly quota exceeded. Used 600/600 lookups on starter plan. Upgrade at plateapi.com.au"}}, {{"Retry-After", "3600"}})});
        auto c = make_client(srv);
        bool caught = false;
        try {
            c.lookup("ABC123", "VIC");
        } catch (const RateLimitError& e) {
            caught = true;
            CHECK(dynamic_cast<const QuotaExceededError*>(&e) != nullptr);
            CHECK_EQ(e.code().value_or(""), "quota_exceeded");
            CHECK_EQ(e.retry_after().value_or(0), 3600.0);
            CHECK(std::string(e.what()).rfind("Monthly quota exceeded", 0) == 0);
        }
        CHECK(caught);
        CHECK_EQ(srv.calls().size(), 1u);
    }
    {
        FakeServer srv({res(429, json{{"code", "quota_exceeded"}, {"error", "Quota exceeded"}})});
        auto c = make_client(srv);
        CHECK_THROWS(c.lookup("ABC123", "VIC"), QuotaExceededError);
    }
}

static void test_server_errors_and_connection() {
    {
        FakeServer srv({res(503, json{{"success", false}, {"vehicle", nullptr}, {"code", "lookup_failed"}, {"error", "Lookup temporarily unavailable. Please retry."}, {"request_id", "req_lf"}})});
        auto c = make_client(srv, 0);
        bool caught = false;
        try {
            c.lookup("ABC123", "VIC");
        } catch (const ServerError& e) {
            caught = true;
            CHECK_EQ(e.code().value_or(""), "lookup_failed");
            CHECK_EQ(e.status_code(), 503);
            CHECK_EQ(e.request_id().value_or(""), "req_lf");
            CHECK_EQ(std::string(e.what()), "Lookup temporarily unavailable. Please retry.");
        }
        CHECK(caught);
    }
    {
        FakeServer srv({res(503, json{{"success", false}, {"code", "unavailable"}, {"data", json::array()}, {"total", 0}}, {{"Retry-After", "0"}}), level("make", {"TOYOTA"})});
        auto c = make_client(srv);
        CHECK(c.vehicles().data == std::vector<std::string>{"TOYOTA"});
        CHECK_EQ(srv.calls().size(), 2u);
    }
    {
        FakeServer srv({res(502, json())});
        auto c = make_client(srv, 0);
        bool caught = false;
        try {
            c.lookup("ABC123", "VIC");
        } catch (const ServerError& e) {
            caught = true;
            CHECK_EQ(std::string(e.what()), "Request failed (HTTP 502)");
            CHECK(!e.code().has_value());
        }
        CHECK(caught);
    }
    {
        FakeServer srv({drop_connection(), ok(found())});
        auto c = make_client(srv, 1);
        CHECK(c.lookup("ABC123", "VIC").success);  // one backoff sleep
        CHECK_EQ(srv.calls().size(), 2u);
    }
    {
        FakeServer srv({drop_connection()});
        auto c = make_client(srv, 0);
        bool caught = false;
        try {
            c.lookup("ABC123", "VIC");
        } catch (const PlateAPIError& e) {
            caught = true;
            CHECK(std::string(e.what()).rfind("Connection failed", 0) == 0);
            CHECK_EQ(e.status_code(), 0);
        }
        CHECK(caught);
    }
}

// ---- vehicles ----

static void test_vehicles_params_and_levels() {
    FakeServer srv({level("engine", {"2.8L"}), level("make", {"ABARTH", "TOYOTA"}), level("year", {2021, 2020}),
                    level("make", {"YAMAHA"}), ok(json{{"success", true}, {"data", json::array()}, {"total", 0}})});
    auto c = make_client(srv);
    VehiclesOptions o;
    o.make = "TOYOTA";
    o.model = "HILUX";
    o.year = 2020;
    o.series = "";
    auto r = c.vehicles(o);
    auto call = srv.calls().at(0);
    CHECK_EQ(call.path, "/api/v1/vehicles");
    CHECK_EQ(call.param("make"), "TOYOTA");
    CHECK_EQ(call.param("year"), "2020");
    CHECK(call.has_param("series"));
    CHECK_EQ(call.param("series"), "");
    CHECK(r.success);
    CHECK_EQ(r.type.value_or(""), "engine");
    CHECK(r.data == std::vector<std::string>{"2.8L"});
    CHECK_EQ(r.total, 1);
    CHECK(r.vehicle_ids().empty());

    CHECK_EQ(c.vehicles().type.value_or(""), "make");
    CHECK(srv.calls().at(1).params.empty());
    VehiclesOptions yo;
    yo.make = "TOYOTA";
    yo.model = "HILUX";
    CHECK(c.vehicles(yo).data == (std::vector<std::string>{"2021", "2020"}));
    VehiclesOptions mo;
    mo.vehicle_type = "motorcycle";
    c.vehicles(mo);
    CHECK_EQ(srv.calls().at(3).param("type"), "motorcycle");
    VehiclesOptions no;
    no.make = "NOPE";
    auto empty = c.vehicles(no);
    CHECK(empty.data.empty());
    CHECK(!empty.type.has_value());
    VehiclesOptions bad;
    bad.vehicle_type = "truck";
    CHECK_THROWS(c.vehicles(bad), std::invalid_argument);
    CHECK_EQ(srv.calls().size(), 5u);
}

static void test_vehicle_level_and_by_id() {
    FakeServer srv({
        level("vehicle", json::array({json{{"vehicle_id", 5434441}, {"select_text", "a"}, {"description", "d"}, {"long_description", "l"}},
                                      json{{"vehicle_id", 2573335}, {"select_text", "b"}}})),
        ok(json{{"success", true}, {"vehicle", RECORD}, {"duration_ms", 2.2}}),
        ok(json{{"success", true}, {"vehicle", json{{"vehicle_id", 7295503}, {"vehicle_type", "car"}, {"make", "TOYOTA"}, {"model", "X"}, {"years", json::array()}, {"detail", "basic"}, {"series", nullptr}}}}),
    });
    auto c = make_client(srv);
    VehiclesOptions o;
    o.make = "KIA";
    o.model = "SELTOS";
    o.year = 2022;
    o.series = "EP81A";
    o.engine = "2.0L";
    o.variant = "x";
    auto r = c.vehicles(o);
    CHECK(r.vehicle_ids() == (std::vector<long long>{5434441, 2573335}));
    CHECK_EQ(r.vehicles.at(0).long_description.value_or(""), "l");
    CHECK(!r.vehicles.at(1).description.has_value());
    CHECK_EQ(r.data.size(), 2u);

    auto rec = c.vehicle_by_id(1380801);
    CHECK_EQ(srv.calls().at(1).path, "/api/v1/vehicles/1380801");
    CHECK(srv.calls().at(1).params.empty());
    CHECK_EQ(rec.vehicle_id.value_or(0), 1380801);
    CHECK_EQ(rec.vehicle_type.value_or(""), "car");
    CHECK_EQ(rec.model.value_or(""), "HILUX SR");
    CHECK_EQ(rec.years.size(), 6u);
    CHECK_EQ(rec.doors.value_or(0), 4);
    CHECK_EQ(rec.drive.value_or(""), "4WD");
    CHECK(!rec.body_size.has_value());
    CHECK_EQ(rec.detail.value_or(""), "full");
    CHECK(json::parse(rec.raw) == RECORD);

    auto basic = c.vehicle_by_id(7295503);
    CHECK_EQ(basic.detail.value_or(""), "basic");
    CHECK(basic.years.empty());
    CHECK(!basic.series.has_value());
    CHECK_THROWS(c.vehicle_by_id(-1), std::invalid_argument);
    CHECK_EQ(srv.calls().size(), 3u);
}

// ---- walker ----

static json vehicle(long long id, const std::string& text) {
    return json{{"vehicle_id", id}, {"select_text", text}, {"description", "desc " + std::to_string(id)},
                {"long_description", "long " + std::to_string(id)}};
}

static std::vector<FakeResponse> hilux_responses(bool trims) {
    std::vector<FakeResponse> r;
    if (trims) r.push_back(level("model", {"HILUX", "HILUX SR", "HILUXX", "CAMRY"}));
    r.push_back(level("year", {2020, 2019}));
    r.push_back(level("series", {"GUN126R"}));
    r.push_back(level("engine", {"2.8L DIE"}));
    r.push_back(level("variant", {"4D Ute"}));
    r.push_back(level("vehicle", json::array({vehicle(100, "4D Ute")})));
    r.push_back(level("series", {"GUN126R"}));
    r.push_back(level("engine", {"2.8L DIE"}));
    r.push_back(level("variant", {"4D Ute"}));
    r.push_back(level("vehicle", json::array({vehicle(100, "4D Ute")})));
    if (trims) {
        r.push_back(level("year", {2019}));
        r.push_back(level("series", {""}));
        r.push_back(level("engine", {"2.8L DIE", "2.4L DIE"}));
        r.push_back(level("variant", {"SR 4D Ute"}));
        r.push_back(level("vehicle", json::array({vehicle(200, "SR 4D Ute"), vehicle(201, "SR 4D Ute")})));
        r.push_back(level("variant", {"SR 4D Ute"}));
        r.push_back(level("vehicle", json::array({vehicle(300, "SR 4D Ute")})));
    }
    return r;
}

static std::vector<long long> ids(const std::vector<WalkedVehicle>& vs) {
    std::vector<long long> out;
    for (const auto& v : vs) out.push_back(v.vehicle_id);
    return out;
}

static void test_walk_with_trims() {
    auto responses = hilux_responses(true);
    FakeServer srv(responses);
    auto c = make_client(srv);
    WalkOptions opts;
    opts.delay_ms = 0;
    std::set<WalkKey> known;
    opts.known = &known;
    auto found_all = c.walk_vehicles("TOYOTA", "HILUX", opts);
    CHECK(ids(found_all) == (std::vector<long long>{100, 200, 201, 300}));
    const auto& first = found_all.at(0);
    CHECK_EQ(first.make, "TOYOTA");
    CHECK_EQ(first.model, "HILUX");
    CHECK_EQ(first.year, 2020);
    CHECK_EQ(first.series, "GUN126R");
    CHECK_EQ(first.engine, "2.8L DIE");
    CHECK_EQ(first.variant, "4D Ute");
    CHECK_EQ(first.description.value_or(""), "desc 100");
    CHECK_EQ(first.vehicle_type, "car");
    CHECK(json::parse(first.raw.raw) == vehicle(100, "4D Ute"));
    CHECK_EQ(found_all.at(1).model, "HILUX SR");
    CHECK_EQ(found_all.at(1).series, "");
    CHECK_EQ(found_all.at(3).engine, "2.4L DIE");
    auto calls = srv.calls();
    CHECK_EQ(calls.at(0).params.size(), 1u);
    CHECK_EQ(calls.at(7).param("year"), "2019");
    CHECK_EQ(calls.at(7).param("series"), "GUN126R");
    CHECK(!calls.at(11).has_param("series"));
    CHECK(calls.at(12).has_param("series"));
    CHECK_EQ(calls.at(12).param("series"), "");
    CHECK_EQ(calls.size(), responses.size());
    CHECK_EQ(known.size(), 4u);
    CHECK(known.count(WalkKey{300, 0}) == 1);
}

static void test_walk_options() {
    {
        FakeServer srv(hilux_responses(false));
        auto c = make_client(srv);
        WalkOptions opts;
        opts.trims = false;
        opts.delay_ms = 0;
        CHECK(ids(c.walk_vehicles("TOYOTA", "HILUX", opts)) == std::vector<long long>{100});
        CHECK_EQ(srv.calls().at(0).param("model"), "HILUX");
    }
    {
        FakeServer srv({level("year", {2021, 2020, 2019}), level("series", {"S"}), level("engine", {"2.8L DIE", "2.4L DIE"}),
                        level("variant", {"V"}), level("vehicle", json::array({vehicle(1, "V")}))});
        auto c = make_client(srv);
        WalkOptions opts;
        opts.trims = false;
        opts.delay_ms = 0;
        opts.year_from = 2020;
        opts.year_to = 2020;
        opts.engine_contains = "2.8l";
        CHECK(ids(c.walk_vehicles("TOYOTA", "HILUX", opts)) == std::vector<long long>{1});
        auto calls = srv.calls();
        for (size_t i = 1; i < calls.size(); ++i) CHECK_EQ(calls.at(i).param("year"), "2020");
        CHECK_EQ(calls.at(3).param("engine"), "2.8L DIE");
    }
    {
        FakeServer srv(hilux_responses(false));
        auto c = make_client(srv);
        WalkOptions opts;
        opts.trims = false;
        opts.delay_ms = 0;
        opts.per_year = true;
        auto rows = c.walk_vehicles("TOYOTA", "HILUX", opts);
        CHECK_EQ(rows.size(), 2u);
        CHECK_EQ(rows.at(0).year, 2020);
        CHECK_EQ(rows.at(1).year, 2019);
        CHECK_EQ(rows.at(1).vehicle_id, 100);
    }
    {
        FakeServer srv(hilux_responses(true));
        auto c = make_client(srv);
        std::set<WalkKey> known{{100, 0}, {200, 0}};
        WalkOptions opts;
        opts.delay_ms = 0;
        opts.known = &known;
        CHECK(ids(c.walk_vehicles("TOYOTA", "HILUX", opts)) == (std::vector<long long>{201, 300}));
        CHECK_EQ(known.size(), 4u);
    }
    {
        FakeServer srv({level("model", {"MT-07"}), level("year", {2022}), level("series", {"RM33"}), level("engine", {"0.7L"}),
                        level("variant", {"MT-07"}), level("vehicle", json::array({vehicle(7076553, "MT-07")}))});
        auto c = make_client(srv);
        WalkOptions opts;
        opts.delay_ms = 0;
        opts.vehicle_type = "motorcycle";
        auto rows = c.walk_vehicles("YAMAHA", "MT-07", opts);
        CHECK_EQ(rows.at(0).vehicle_type, "motorcycle");
        for (const auto& call : srv.calls()) CHECK_EQ(call.param("type"), "motorcycle");
    }
}

static void test_walk_errors_stop_and_validation() {
    {
        auto responses = hilux_responses(false);
        responses[5] = res(429, json{{"detail", "Vehicle query rate limit exceeded. Try again later."}}, {{"Retry-After", "7200"}});
        FakeServer srv(responses);
        auto c = make_client(srv);
        WalkOptions opts;
        opts.trims = false;
        opts.delay_ms = 0;
        std::vector<long long> seen;
        bool caught = false;
        try {
            c.walk_vehicles("TOYOTA", "HILUX", opts, [&seen](const WalkedVehicle& v) {
                seen.push_back(v.vehicle_id);
                return true;
            });
        } catch (const RateLimitError& e) {
            caught = true;
            CHECK_EQ(e.retry_after().value_or(0), 7200.0);
        }
        CHECK(caught);
        CHECK(seen == std::vector<long long>{100});
    }
    {
        FakeServer srv(hilux_responses(true));
        auto c = make_client(srv);
        WalkOptions opts;
        opts.delay_ms = 0;
        int n = 0;
        c.walk_vehicles("TOYOTA", "HILUX", opts, [&n](const WalkedVehicle&) { return ++n < 2; });
        CHECK_EQ(n, 2);
    }
    {
        FakeServer srv({});
        auto c = make_client(srv);
        WalkOptions bad_years;
        bad_years.year_from = 2020;
        bad_years.year_to = 2019;
        WalkOptions bad_delay;
        bad_delay.delay_ms = -1;
        WalkOptions bad_type;
        bad_type.vehicle_type = "bus";
        CHECK_THROWS(c.walk_vehicles("", "HILUX"), std::invalid_argument);
        CHECK_THROWS(c.walk_vehicles("TOYOTA", " "), std::invalid_argument);
        CHECK_THROWS(c.walk_vehicles("TOYOTA", "HILUX", bad_years), std::invalid_argument);
        CHECK_THROWS(c.walk_vehicles("TOYOTA", "HILUX", bad_delay), std::invalid_argument);
        CHECK_THROWS(c.walk_vehicles("TOYOTA", "HILUX", bad_type), std::invalid_argument);
        CHECK(srv.calls().empty());
    }
}

// ---- account ----

static void test_usage_logs_health() {
    FakeServer srv({
        ok(json{{"email", "a@b.c"}, {"plan", "starter"}, {"monthly_limit", 600}, {"used_this_month", 12}, {"remaining", 588},
                {"percent_used", 2.0}, {"rate_limit_per_min", 10}, {"period_start", "2026-09-07 00:00:00"}, {"topup_credits", 40}}),
        ok(json{{"logs", json::array({json{{"plate", "ABC123"}, {"success", 1}, {"request_id", "req_1"}}})}, {"count", 1}, {"total", 9}, {"limit", 50}, {"offset", 10}}),
        ok(json{{"status", "ok"}}),
        res(503, json{{"detail", "down"}}),
    });
    auto c = make_client(srv);
    auto u = c.usage();
    CHECK_EQ(u.plan.value_or(""), "starter");
    CHECK_EQ(u.monthly_limit, 600);
    CHECK_EQ(u.topup_credits, 40);
    CHECK(!u.period_end.has_value());
    LogsOptions lo;
    lo.limit = 50;
    lo.offset = 10;
    lo.since = "2026-10-01T00:00:00";
    lo.plate = "ABC123";
    lo.success = false;
    auto logs = c.logs(lo);
    auto call = srv.calls().at(1);
    CHECK_EQ(call.param("limit"), "50");
    CHECK_EQ(call.param("offset"), "10");
    CHECK_EQ(call.param("since"), "2026-10-01T00:00:00");
    CHECK_EQ(call.param("plate"), "ABC123");
    CHECK_EQ(call.param("success"), "false");
    CHECK_EQ(logs.logs.at(0).request_id.value_or(""), "req_1");
    CHECK_EQ(logs.total, 9);
    auto h = c.health();
    CHECK_EQ(h.status, "ok");
    CHECK(!srv.calls().at(2).has_header("x-api-key"));
    CHECK_THROWS(c.health(), ServerError);  // single attempt, no retry
    CHECK_EQ(srv.calls().size(), 4u);
}

static void test_quick_start_from_010() {
    FakeServer srv({ok(json{{"success", true}, {"vehicle", json{{"make", "TOYOTA"}, {"model", "HILUX"}, {"lowest_year", 2015}}}, {"alternatives", json::array()}})});
    auto c = make_client(srv);
    auto result = c.lookup("ABC123", "VIC");
    if (result.success && result.vehicle) {
        CHECK_EQ(result.vehicle->make.value_or("") + " " + result.vehicle->model.value_or(""), "TOYOTA HILUX");
        CHECK_EQ(result.vehicle->year.value_or(0), 2015);
    }
    CHECK(result.alternatives.empty());
}

int main() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    struct {
        const char* name;
        void (*fn)();
    } tests[] = {
        {"exact_lookup", test_exact_lookup},
        {"multiple_ambiguous_not_found", test_multiple_ambiguous_not_found},
        {"sandbox_headers_and_internal_error", test_sandbox_headers_and_internal_error},
        {"lookup_validation", test_lookup_validation},
        {"error_mapping", test_error_mapping},
        {"rate_limits_and_quota", test_rate_limits_and_quota},
        {"server_errors_and_connection", test_server_errors_and_connection},
        {"vehicles_params_and_levels", test_vehicles_params_and_levels},
        {"vehicle_level_and_by_id", test_vehicle_level_and_by_id},
        {"walk_with_trims", test_walk_with_trims},
        {"walk_options", test_walk_options},
        {"walk_errors_stop_and_validation", test_walk_errors_stop_and_validation},
        {"usage_logs_health", test_usage_logs_health},
        {"quick_start_from_010", test_quick_start_from_010},
    };
    for (const auto& t : tests) {
        int before = g_failures;
        try {
            t.fn();
        } catch (const std::exception& e) {
            ++g_failures;
            std::cerr << t.name << ": unexpected exception: " << e.what() << "\n";
        }
        std::cout << (g_failures == before ? "ok   " : "FAIL ") << t.name << "\n";
    }
    std::cout << g_checks << " checks, " << g_failures << " failures\n";
    curl_global_cleanup();
    return g_failures == 0 ? 0 : 1;
}
