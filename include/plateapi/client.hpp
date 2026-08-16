#pragma once

#include <memory>
#include <string>

#include "errors.hpp"
#include "types.hpp"

namespace plateapi {

class PlateAPI {
public:
    explicit PlateAPI(const std::string& api_key,
                      const ClientOptions& options = {});
    ~PlateAPI();

    PlateAPI(const PlateAPI&) = delete;
    PlateAPI& operator=(const PlateAPI&) = delete;
    PlateAPI(PlateAPI&&) noexcept;
    PlateAPI& operator=(PlateAPI&&) noexcept;

    LookupResult lookup(const std::string& plate, const std::string& state,
                        bool detailed = false);

    VehiclesResult vehicles(const VehiclesOptions& options = {});

    Usage usage();

    LogsResult logs(const LogsOptions& options = {});

    HealthStatus health();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace plateapi
