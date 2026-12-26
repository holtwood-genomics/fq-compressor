// =============================================================================
// fq-compressor - In-Flight Limiter Tests
// =============================================================================

#include "fqc/pipeline/in_flight_limiter.h"

#include "fqc/pipeline/mpmc_queue.h"

#include <atomic>
#include <future>
#include <optional>
#include <thread>

#include <gtest/gtest.h>

using fqc::pipeline::InFlightLimiter;
using fqc::pipeline::InFlightPermit;
using fqc::pipeline::MpmcQueue;
using fqc::pipeline::pushWithCredit;

namespace {

struct CreditedItem {
    int value = 0;
    std::optional<InFlightPermit> credit;
};

}  // namespace

TEST(InFlightLimiterTest, BlocksAboveCapacityUntilPermitIsReleased) {
    InFlightLimiter limiter(1);
    auto held = limiter.acquire();
    ASSERT_TRUE(held.has_value());

    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    std::atomic<bool> acquired{false};
    std::jthread waiter([&](std::stop_token st) {
        entered.set_value();
        acquired.store(limiter.acquire(st).has_value());
    });

    enteredFuture.wait();
    EXPECT_FALSE(acquired.load());
    held.reset();
    waiter.join();

    EXPECT_TRUE(acquired.load());
    EXPECT_EQ(limiter.highWater(), 1U);
}

TEST(InFlightLimiterTest, StopTokenCancelsBlockedAcquire) {
    InFlightLimiter limiter(1);
    auto held = limiter.acquire();
    ASSERT_TRUE(held.has_value());

    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    std::stop_source stopSource;
    std::atomic<bool> acquired{true};
    std::jthread waiter([&](std::stop_token) {
        entered.set_value();
        acquired.store(limiter.acquire(stopSource.get_token()).has_value());
    });

    enteredFuture.wait();
    stopSource.request_stop();
    waiter.join();

    EXPECT_FALSE(acquired.load());
}

TEST(InFlightLimiterTest, OwnerReservationPreventsCrossOwnerStarvation) {
    InFlightLimiter limiter(2, 2);
    auto owner0 = limiter.acquire(0);
    auto owner1 = limiter.acquire(1);
    ASSERT_TRUE(owner0.has_value());
    ASSERT_TRUE(owner1.has_value());

    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    std::atomic<bool> acquired{false};
    std::jthread waiter([&](std::stop_token st) {
        entered.set_value();
        acquired.store(limiter.acquire(0, st).has_value());
    });

    enteredFuture.wait();
    EXPECT_FALSE(acquired.load());
    owner0.reset();
    waiter.join();

    EXPECT_TRUE(acquired.load());
}

TEST(InFlightLimiterTest, PermitRecordsCreditKindWithoutFifoInference) {
    InFlightLimiter limiter(2, 1);
    auto reserved = limiter.acquire(0);
    auto shared = limiter.acquire(0);
    ASSERT_TRUE(reserved.has_value());
    ASSERT_TRUE(shared.has_value());

    // Releasing the shared permit first must free shared capacity even though
    // owner 0's reserved credit is still held.
    shared.reset();
    auto sharedAgain = limiter.acquire();
    ASSERT_TRUE(sharedAgain.has_value());
}

TEST(InFlightLimiterTest, MoveTransfersOwnershipWithoutDoubleRelease) {
    InFlightLimiter limiter(1);
    auto source = limiter.acquire();
    ASSERT_TRUE(source.has_value());
    InFlightPermit destination = std::move(*source);
    EXPECT_TRUE(destination);
    EXPECT_FALSE(*source);
    destination.reset();
    EXPECT_FALSE(destination);
    EXPECT_TRUE(limiter.acquire().has_value());
}

TEST(InFlightLimiterTest, PushWithCreditReturnsCreditWhenQueueRejects) {
    InFlightLimiter limiter(1);
    MpmcQueue<CreditedItem, 2> queue;
    queue.close();

    EXPECT_FALSE(pushWithCredit(limiter, queue, CreditedItem{7, {}}));
    // The rejected push must return the credit rather than leaking it.
    EXPECT_TRUE(limiter.acquire().has_value());
}

TEST(InFlightLimiterTest, PushWithCreditReturnsOwnerCreditWhenQueueRejects) {
    InFlightLimiter limiter(1, 1);
    MpmcQueue<CreditedItem, 2> queue;
    queue.close();

    EXPECT_FALSE(pushWithCredit(limiter, 0, queue, CreditedItem{7, {}}));
    EXPECT_TRUE(limiter.acquire(0).has_value());
}

TEST(InFlightLimiterTest, PushWithCreditStopsWithoutAcquiring) {
    InFlightLimiter limiter(1);
    MpmcQueue<CreditedItem, 2> queue;
    std::stop_source stop;
    stop.request_stop();

    EXPECT_FALSE(pushWithCredit(limiter, queue, CreditedItem{7, {}}, stop.get_token()));
    EXPECT_TRUE(limiter.acquire().has_value());
}

TEST(InFlightLimiterTest, PushWithCreditHoldsCreditUntilItemIsDestroyed) {
    InFlightLimiter limiter(1);
    MpmcQueue<CreditedItem, 2> queue;

    ASSERT_TRUE(pushWithCredit(limiter, queue, CreditedItem{7, {}}));
    auto item = queue.pop();
    ASSERT_TRUE(item.has_value());
    EXPECT_EQ(item->value, 7);
    EXPECT_EQ(limiter.highWater(), 1U);
    item.reset();
    EXPECT_TRUE(limiter.acquire().has_value());
}
