// =============================================================================
// fq-compressor - In-Flight Frame Limiter
// =============================================================================

#pragma once

#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

namespace fqc::pipeline {

class InFlightLimiter;

/// Move-only ownership token for one in-flight frame credit. The permit
/// records whether it consumed an owner-reserved or shared credit at acquire
/// time, so release never has to infer the kind from owner state or FIFO order.
/// Destruction returns the credit automatically; pipelines must keep the
/// limiter alive until every queue/orderer that may still hold permits is gone.
class InFlightPermit {
public:
    InFlightPermit() noexcept = default;
    ~InFlightPermit() {
        reset();
    }

    InFlightPermit(const InFlightPermit&) = delete;
    auto operator=(const InFlightPermit&) -> InFlightPermit& = delete;

    InFlightPermit(InFlightPermit&& other) noexcept
        : limiter_(std::exchange(other.limiter_, nullptr)),
          owner_(other.owner_),
          reserved_(other.reserved_) {}

    auto operator=(InFlightPermit&& other) noexcept -> InFlightPermit& {
        if (this != &other) {
            reset();
            limiter_ = std::exchange(other.limiter_, nullptr);
            owner_ = other.owner_;
            reserved_ = other.reserved_;
        }
        return *this;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return limiter_ != nullptr;
    }

    void reset() noexcept;

private:
    friend class InFlightLimiter;
    InFlightPermit(InFlightLimiter* limiter, std::size_t owner, bool reserved) noexcept
        : limiter_(limiter), owner_(owner), reserved_(reserved) {}

    InFlightLimiter* limiter_ = nullptr;
    std::size_t owner_ = 0;
    bool reserved_ = false;
};

/// Limits the number of frames owned by a pipeline after source submission.
///
/// The limiter is intentionally separate from the inter-stage queues: a writer
/// may remove out-of-order frames from the final queue and hold them in a
/// reorder buffer, so queue capacity alone cannot bound total in-flight work.
/// A source acquires one permit before enqueueing a frame; the permit moves
/// with that frame through the pipeline and is returned when the frame reaches
/// its ordered sink and is destroyed.
class InFlightLimiter {
public:
    /// `reservedOwners` gives each owner in `[0, reservedOwners)` one credit
    /// that other owners cannot consume. It must not exceed `capacity`.
    explicit InFlightLimiter(std::size_t capacity, std::size_t reservedOwners = 0)
        : kCapacity(capacity),
          kSharedCapacity(capacity - reservedOwners),
          reservedInUse_(reservedOwners, false) {
        assert(capacity > 0 && "in-flight limiter: capacity must be positive");
        assert(reservedOwners <= capacity && "in-flight limiter: reserved owners exceed capacity");
    }

    ~InFlightLimiter() {
        assert(inFlight_ == 0 && "in-flight limiter destroyed with outstanding permits");
    }

    InFlightLimiter(const InFlightLimiter&) = delete;
    InFlightLimiter& operator=(const InFlightLimiter&) = delete;

    /// Acquire one credit, or return nullopt when cancellation is requested.
    [[nodiscard]] auto acquire(std::stop_token st = {}) -> std::optional<InFlightPermit> {
        return acquire(kNoOwner, std::move(st));
    }

    /// Acquire one credit for `owner`, keeping one credit available to each
    /// owner even when the shared portion of the window is full.
    [[nodiscard]] auto acquire(std::size_t owner,
                               std::stop_token st = {}) -> std::optional<InFlightPermit> {
        assert((owner == kNoOwner || owner < reservedInUse_.size()) &&
               "in-flight limiter: owner index out of range");
        std::unique_lock lock(m_);
        cv_.wait(lock, st, [&] { return st.stop_requested() || canAcquireLocked(owner); });
        if (st.stop_requested()) {
            return std::nullopt;
        }
        bool reserved = false;
        if (owner != kNoOwner && owner < reservedInUse_.size() && !reservedInUse_[owner]) {
            reservedInUse_[owner] = true;
            reserved = true;
        } else {
            ++sharedInFlight_;
        }
        ++inFlight_;
        if (inFlight_ > highWater_) {
            highWater_ = inFlight_;
        }
        return InFlightPermit{this, owner, reserved};
    }

    /// Return the largest number of simultaneously acquired credits.
    [[nodiscard]] auto highWater() const -> std::size_t {
        const std::lock_guard lock(m_);
        return highWater_;
    }

private:
    friend class InFlightPermit;
    static constexpr std::size_t kNoOwner = static_cast<std::size_t>(-1);

    void releaseCredit(std::size_t owner, bool reserved) {
        assert((owner == kNoOwner || owner < reservedInUse_.size()) &&
               "in-flight limiter: owner index out of range");
        {
            const std::lock_guard lock(m_);
            if (reserved) {
                assert(owner != kNoOwner && owner < reservedInUse_.size() &&
                       reservedInUse_[owner] &&
                       "in-flight limiter: reserved credit already released");
                reservedInUse_[owner] = false;
            } else {
                assert(sharedInFlight_ > 0 &&
                       "in-flight limiter: release without a matching acquire");
                --sharedInFlight_;
            }
            assert(inFlight_ > 0 && "in-flight limiter: release without a matching acquire");
            --inFlight_;
        }
        if (reserved) {
            // Each waiter has a different owner-specific predicate; notify_one
            // could repeatedly wake only owners whose reserved slot is busy.
            cv_.notify_all();
        } else {
            cv_.notify_one();
        }
    }

    [[nodiscard]] auto canAcquireLocked(std::size_t owner) const -> bool {
        return inFlight_ < kCapacity &&
            (owner != kNoOwner && owner < reservedInUse_.size() && !reservedInUse_[owner]
                 ? true
                 : sharedInFlight_ < kSharedCapacity);
    }

    const std::size_t kCapacity;
    const std::size_t kSharedCapacity;
    mutable std::mutex m_;
    std::condition_variable_any cv_;
    std::size_t inFlight_ = 0;
    std::size_t sharedInFlight_ = 0;
    std::size_t highWater_ = 0;
    std::vector<bool> reservedInUse_;
};

inline void InFlightPermit::reset() noexcept {
    if (limiter_ != nullptr) {
        limiter_->releaseCredit(owner_, reserved_);
        limiter_ = nullptr;
        owner_ = 0;
        reserved_ = false;
    }
}

/// Acquire one credit, attach it to `item.credit`, and push. If the push is
/// refused, destroying the item returns the credit automatically.
template <typename Queue, typename Item>
[[nodiscard]] auto pushWithCredit(InFlightLimiter& limiter,
                                  Queue& queue,
                                  Item item,
                                  std::stop_token st = {}) -> bool {
    auto permit = limiter.acquire(st);
    if (!permit.has_value()) {
        return false;
    }
    assert(!item.credit.has_value() && "pushWithCredit item already carries a permit");
    item.credit.emplace(std::move(*permit));
    return queue.push(std::move(item), st);
}

/// Owner-reserved variant used by parallel parsers: the permit records the
/// owner and credit kind, then travels with the frame to the ordered sink.
template <typename Queue, typename Item>
[[nodiscard]] auto pushWithCredit(InFlightLimiter& limiter,
                                  std::size_t owner,
                                  Queue& queue,
                                  Item item,
                                  std::stop_token st = {}) -> bool {
    auto permit = limiter.acquire(owner, st);
    if (!permit.has_value()) {
        return false;
    }
    assert(!item.credit.has_value() && "pushWithCredit item already carries a permit");
    item.credit.emplace(std::move(*permit));
    return queue.push(std::move(item), st);
}

}  // namespace fqc::pipeline
