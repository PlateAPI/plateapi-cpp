#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "errors.hpp"
#include "types.hpp"
#include "version.hpp"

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

    // Resolve a plate. A plate that does not resolve is a normal result with success == false
    // (and code == "not_found"), not an exception.
    LookupResult lookup(const std::string& plate, const std::string& state,
                        bool detailed = false);

    // One level of the vehicle database cascade.
    VehiclesResult vehicles(const VehiclesOptions& options = {});

    // One vehicle record. An unknown ID throws NotFoundError.
    VehicleRecord vehicle_by_id(long long vehicle_id);

    // Walk the cascade for one make and model (and, by default, its trims) and call fn for
    // each vehicle the first time it is seen. Return false from fn to stop the walk.
    void walk_vehicles(const std::string& make, const std::string& model,
                       const WalkOptions& options,
                       const std::function<bool(const WalkedVehicle&)>& fn);

    // The same walk, collected into a vector.
    std::vector<WalkedVehicle> walk_vehicles(const std::string& make,
                                             const std::string& model,
                                             const WalkOptions& options = {});

    // One page of vehicles added, updated or merged since options.since. Pass since for the
    // first page, then cursor = next_cursor while has_more. Needs since or cursor.
    VehicleChangesResult vehicle_changes(const VehicleChangesOptions& options);

    // Every change since options.since, following next_cursor to the last page, as one result
    // (cursor is ignored). Store its until and pass it as since on the next sync.
    VehicleChangesResult all_vehicle_changes(const VehicleChangesOptions& options);

    Usage usage();

    LogsResult logs(const LogsOptions& options = {});

    // No key is sent, no quota is used, and a single attempt is made.
    HealthStatus health();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace plateapi
