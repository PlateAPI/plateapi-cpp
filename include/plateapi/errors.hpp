#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace plateapi {

// Base of every error thrown by the SDK. status_code() is the HTTP status (0 for connection
// failures), code() the API's machine code when it sent one (not_found, lookup_failed,
// unavailable, quota_exceeded) and request_id() the request ID from the body or the
// X-Request-ID header. The message is the API's own text.
class PlateAPIError : public std::runtime_error {
public:
    explicit PlateAPIError(const std::string& message, int status_code = 0,
                           std::optional<std::string> code = std::nullopt,
                           std::optional<std::string> request_id = std::nullopt)
        : std::runtime_error(message),
          status_code_(status_code),
          code_(std::move(code)),
          request_id_(std::move(request_id)) {}

    int status_code() const noexcept { return status_code_; }
    const std::optional<std::string>& code() const noexcept { return code_; }
    const std::optional<std::string>& request_id() const noexcept { return request_id_; }

private:
    int status_code_;
    std::optional<std::string> code_;
    std::optional<std::string> request_id_;
};

// HTTP 400: invalid plate, state, cascade value, vehicle ID or changes feed parameter.
class BadRequestError : public PlateAPIError {
public:
    explicit BadRequestError(const std::string& message = "Bad request",
                             std::optional<std::string> request_id = std::nullopt,
                             std::optional<std::string> code = std::nullopt)
        : PlateAPIError(message, 400, std::move(code), std::move(request_id)) {}
};

// HTTP 401: missing, invalid or deactivated API key, or email not verified.
class AuthenticationError : public PlateAPIError {
public:
    explicit AuthenticationError(const std::string& message = "Invalid API key",
                                 std::optional<std::string> request_id = std::nullopt,
                                 std::optional<std::string> code = std::nullopt)
        : PlateAPIError(message, 401, std::move(code), std::move(request_id)) {}
};

// HTTP 403: IP not on the key's allowlist, account banned, or the vehicle database needs a
// Starter plan or above.
class PermissionDeniedError : public PlateAPIError {
public:
    explicit PermissionDeniedError(const std::string& message = "Permission denied",
                                   std::optional<std::string> request_id = std::nullopt,
                                   std::optional<std::string> code = std::nullopt)
        : PlateAPIError(message, 403, std::move(code), std::move(request_id)) {}
};

// HTTP 404: no vehicle with that vehicle_id.
class NotFoundError : public PlateAPIError {
public:
    explicit NotFoundError(const std::string& message = "Not found",
                           std::optional<std::string> request_id = std::nullopt,
                           std::optional<std::string> code = std::string("not_found"))
        : PlateAPIError(message, 404, std::move(code), std::move(request_id)) {}
};

// HTTP 429. retry_after() is the server's Retry-After in seconds, if sent.
class RateLimitError : public PlateAPIError {
public:
    explicit RateLimitError(const std::string& message = "Rate limit exceeded",
                            std::optional<double> retry_after = std::nullopt,
                            std::optional<std::string> request_id = std::nullopt,
                            std::optional<std::string> code = std::nullopt)
        : PlateAPIError(message, 429, std::move(code), std::move(request_id)),
          retry_after_(retry_after) {}

    std::optional<double> retry_after() const noexcept { return retry_after_; }

private:
    std::optional<double> retry_after_;
};

// HTTP 429 because the monthly lookup quota is used up. Also a RateLimitError.
class QuotaExceededError : public RateLimitError {
public:
    explicit QuotaExceededError(const std::string& message = "Monthly quota exceeded",
                                std::optional<double> retry_after = std::nullopt,
                                std::optional<std::string> request_id = std::nullopt)
        : RateLimitError(message, retry_after, std::move(request_id),
                         std::string("quota_exceeded")) {}
};

// HTTP 5xx after retries. code() is lookup_failed or unavailable when the API sent one.
class ServerError : public PlateAPIError {
public:
    explicit ServerError(const std::string& message, int status_code = 500,
                         std::optional<double> retry_after = std::nullopt,
                         std::optional<std::string> code = std::nullopt,
                         std::optional<std::string> request_id = std::nullopt)
        : PlateAPIError(message, status_code, std::move(code), std::move(request_id)),
          retry_after_(retry_after) {}

    std::optional<double> retry_after() const noexcept { return retry_after_; }

private:
    std::optional<double> retry_after_;
};

}  // namespace plateapi
