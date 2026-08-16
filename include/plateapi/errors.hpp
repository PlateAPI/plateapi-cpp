#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace plateapi {

class PlateAPIError : public std::runtime_error {
public:
    explicit PlateAPIError(const std::string& message, int status_code = 0)
        : std::runtime_error(message), status_code_(status_code) {}

    int status_code() const noexcept { return status_code_; }

private:
    int status_code_;
};

class AuthenticationError : public PlateAPIError {
public:
    AuthenticationError()
        : PlateAPIError("Invalid API key", 401) {}
};

class RateLimitError : public PlateAPIError {
public:
    explicit RateLimitError(const std::string& message = "Rate limit exceeded",
                            std::optional<double> retry_after = std::nullopt)
        : PlateAPIError(message, 429), retry_after_(retry_after) {}

    std::optional<double> retry_after() const noexcept { return retry_after_; }

private:
    std::optional<double> retry_after_;
};

class QuotaExceededError : public PlateAPIError {
public:
    QuotaExceededError()
        : PlateAPIError("Monthly quota exceeded", 429) {}
};

class ServerError : public PlateAPIError {
public:
    explicit ServerError(const std::string& message, int status_code = 500,
                         std::optional<double> retry_after = std::nullopt)
        : PlateAPIError(message, status_code), retry_after_(retry_after) {}

    std::optional<double> retry_after() const noexcept { return retry_after_; }

private:
    std::optional<double> retry_after_;
};

}  // namespace plateapi
