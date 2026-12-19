#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace island {

/// Runs ordered priority tiers with bounded hedged concurrency.
/// - Tier 0 launches immediately; subsequent tiers launch after `hedgeDelay` (or immediately
///   when an in-flight tier finishes with a miss) while keeping active tasks <= `maxInFlight`.
/// - Preserves strict tier priority: if tier `k` succeeds, all lower-priority tiers `j > k`
///   are immediately canceled, and tier `k` is returned as soon as all higher-priority tiers
///   `0..k-1` have completed without a hit.
/// - On `parentStop`, all tier stop sources are immediately canceled and all spawned threads
///   are cleanly joined before returning.
template <typename T>
std::optional<T> runHedgedTiers(
    const std::vector<std::function<std::optional<T>(std::stop_token)>>& tiers,
    std::stop_token parentStop,
    std::size_t maxInFlight = 4,
    std::chrono::milliseconds hedgeDelay = std::chrono::milliseconds(40)) {
    const std::size_t count = tiers.size();
    if (count == 0 || parentStop.stop_requested()) return std::nullopt;
    if (maxInFlight == 0) maxInFlight = 1;
    if (maxInFlight > 4) maxInFlight = 4; // Respect per-host & worker concurrency bounds.

    struct SharedState {
        std::mutex mtx;
        std::condition_variable cv;
        std::vector<std::stop_source> stopSources;
        std::vector<bool> launched;
        std::vector<bool> finished;
        std::vector<std::optional<T>> results;
        std::size_t inFlight = 0;
        std::size_t nextToLaunch = 0;
        std::size_t bestWinner;

        explicit SharedState(std::size_t n)
            : stopSources(n), launched(n, false), finished(n, false), results(n), bestWinner(n) {}
    };

    auto state = std::make_shared<SharedState>(count);

    std::stop_callback parentCancel(parentStop, [state]() {
        std::lock_guard lk(state->mtx);
        for (auto& ss : state->stopSources) {
            ss.request_stop();
        }
        state->cv.notify_all();
    });

    std::vector<std::thread> threads;
    threads.reserve(count);

    auto launchTier = [&](std::size_t idx) {
        state->launched[idx] = true;
        ++state->inFlight;
        auto token = state->stopSources[idx].get_token();
        threads.emplace_back([state, idx, fn = tiers[idx], token]() {
            std::optional<T> res;
            if (!token.stop_requested()) {
                res = fn(token);
            }
            std::lock_guard lk(state->mtx);
            state->finished[idx] = true;
            --state->inFlight;
            if (res.has_value() && !token.stop_requested()) {
                state->results[idx] = std::move(res);
                if (idx < state->bestWinner) {
                    state->bestWinner = idx;
                    // Immediately cancel all lower-priority tiers so losing RPCs stop right away.
                    for (std::size_t j = idx + 1; j < state->stopSources.size(); ++j) {
                        state->stopSources[j].request_stop();
                    }
                }
            }
            state->cv.notify_all();
        });
    };

    auto winnerFinalizedLocked = [&]() -> bool {
        if (state->bestWinner >= count) return false;
        for (std::size_t i = 0; i < state->bestWinner; ++i) {
            if (!state->finished[i]) return false;
        }
        return true;
    };

    auto allDoneLocked = [&]() -> bool {
        for (std::size_t i = 0; i < count; ++i) {
            if (!state->finished[i]) return false;
        }
        return true;
    };

    std::optional<T> finalResult;
    {
        std::unique_lock lk(state->mtx);
        auto nextLaunchAt = std::chrono::steady_clock::now();

        for (;;) {
            if (parentStop.stop_requested()) {
                for (auto& ss : state->stopSources) ss.request_stop();
                break;
            }
            if (winnerFinalizedLocked()) {
                finalResult = std::move(state->results[state->bestWinner]);
                for (auto& ss : state->stopSources) ss.request_stop();
                break;
            }
            if (allDoneLocked()) {
                break;
            }

            const auto now = std::chrono::steady_clock::now();
            const bool canLaunchMore =
                state->nextToLaunch < state->bestWinner &&
                state->inFlight < maxInFlight;

            if (canLaunchMore && (state->inFlight == 0 || now >= nextLaunchAt)) {
                const std::size_t idx = state->nextToLaunch++;
                launchTier(idx);
                nextLaunchAt = now + hedgeDelay;
                continue;
            }

            if (canLaunchMore) {
                const std::size_t prevInFlight = state->inFlight;
                state->cv.wait_until(lk, nextLaunchAt, [&]() {
                    return parentStop.stop_requested() ||
                           winnerFinalizedLocked() ||
                           allDoneLocked() ||
                           state->inFlight < prevInFlight;
                });
                // If an active tier finished with a miss, allow immediate launch of next tier.
                if (state->inFlight < prevInFlight) {
                    nextLaunchAt = std::chrono::steady_clock::now();
                }
            } else {
                state->cv.wait(lk, [&]() {
                    return parentStop.stop_requested() ||
                           winnerFinalizedLocked() ||
                           allDoneLocked() ||
                           (state->nextToLaunch < state->bestWinner && state->inFlight < maxInFlight);
                });
            }
        }
    }

    for (auto& t : threads) {
        if (t.joinable()) t.join();
    }

    if (parentStop.stop_requested()) return std::nullopt;
    return finalResult;
}

/// Atomically writes `content` to `cacheFile` only if `isStillActive()` remains true
/// right before the rename, so a canceled track never overwrites cache files for a newer song.
template <typename ActivePred>
inline bool writeCacheAtomicallyIfActive(const std::filesystem::path& cacheFile,
                                         std::string_view content,
                                         uint64_t generation,
                                         uint64_t revision,
                                         ActivePred&& isStillActive) {
    if (cacheFile.empty() || content.empty() || !isStillActive()) return false;
    std::error_code ec;
    std::filesystem::create_directories(cacheFile.parent_path(), ec);
    if (ec) return false;

    auto tmpPath = cacheFile;
    tmpPath += ".tmp." + std::to_string(generation) + "." + std::to_string(revision);
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(tmpPath, ec);
            return false;
        }
    }

    if (!isStillActive()) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    std::filesystem::rename(tmpPath, cacheFile, ec);
    if (ec) {
        // Fallback cleanup if rename failed
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    return true;
}

} // namespace island
