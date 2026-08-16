#include <iostream>

#include <plateapi/client.hpp>

int main() {
    try {
        plateapi::PlateAPI client("pk_live_your_api_key");

        auto health = client.health();
        std::cout << "API status: " << health.status << "\n";

        auto result = client.lookup("TEST123", "VIC");
        if (result.success && result.vehicle) {
            std::cout << "Make: " << result.vehicle->make.value_or("") << "\n";
            std::cout << "Model: " << result.vehicle->model.value_or("") << "\n";
            std::cout << "Year range: " << result.vehicle->year_range.value_or("") << "\n";
            std::cout << "Body: " << result.vehicle->body.value_or("") << "\n";
            std::cout << "Engine: " << result.vehicle->engine.value_or("") << "\n";
            std::cout << "Duration: " << result.duration_ms.value_or(0) << "ms\n";
            std::cout << "Request ID: " << result.request_id.value_or("") << "\n";
        }

        if (!result.alternatives.empty()) {
            std::cout << "\nAlternatives:\n";
            for (const auto& alt : result.alternatives) {
                std::cout << "  " << alt.make.value_or("") << " "
                          << alt.model.value_or("") << " ("
                          << alt.year_range.value_or("") << ")\n";
            }
        }

        if (result.rate_limit.remaining) {
            std::cout << "\nLookups remaining: " << *result.rate_limit.remaining
                      << "\n";
        }

    } catch (const plateapi::AuthenticationError& e) {
        std::cerr << "Auth error: " << e.what() << "\n";
        return 1;
    } catch (const plateapi::QuotaExceededError& e) {
        std::cerr << "Quota exceeded\n";
        return 1;
    } catch (const plateapi::RateLimitError& e) {
        std::cerr << "Rate limited";
        if (e.retry_after())
            std::cerr << " (retry after " << *e.retry_after() << "s)";
        std::cerr << "\n";
        return 1;
    } catch (const plateapi::PlateAPIError& e) {
        std::cerr << "API error: " << e.what() << " (status "
                  << e.status_code() << ")\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
