// U29 · 按实例内的有序采样去重，缺失与零值分开表达。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "activity-history.hpp"
#include "activity-journal.hpp"
#include "hourly-traffic-history.hpp"

#include <QtTest/QTest>

#include <limits>

using namespace nuclearboat::sdk::application;

class ActivityHistoryTests : public QObject {
    Q_OBJECT
private slots:
    void midnightIsLocalAndBucketsCannotOverflowOrReadTheFuture() {
        struct Source final : TrafficStore {
            std::vector<TrafficHour> rows;
            std::optional<std::uint64_t> beginStream() override { return 1; }
            bool accumulate(const TrafficWrite&) override { return false; }
            std::optional<std::vector<TrafficHour>> readHours(std::uint64_t first,
                                                              std::uint64_t end) override {
                std::vector<TrafficHour> result;
                for (const auto& row : rows)
                    if (row.utcHour >= first && row.utcHour < end)
                        result.push_back(row);
                return result;
            }
        };
        auto store = std::make_shared<Source>();
        constexpr std::uint64_t day = 2400 - 8;
        store->rows = {{day - 145, 900, 0, false, true}, {day - 144, 1, 10, false, true},
                       {day - 2, 0, 0, true, false},     {day - 1, 2, 20, false, true},
                       {day, 3, 30, false, true},        {day + 1, 0, 0, false, true},
                       {day + 2, 0, 0, true, false},     {day + 4, 1000, 20, false, true}};
        std::uint64_t now = (day + 3) * 3600000;
        HourlyTrafficHistory stats(store, [&] { return now; }, 8);
        auto today = stats.summarize(false);
        QVERIFY(today && today->firstUtcHour == day && today->points.size() == 24);
        QVERIFY(today->points[1].measured && !today->points[1].gap);
        QVERIFY(!today->points[2].measured && today->points[2].gap);
        QVERIFY(!today->points[3].measured && !today->points[3].gap);
        QCOMPARE(today->uploadBytes, 3u);
        auto week = stats.summarize(true);
        QVERIFY(week && week->points.size() == 7 && week->firstUtcHour == day - 144 &&
                week->uploadBytes == 6 && week->downloadBytes == 60);
        QVERIFY(week->points[5].gap && week->points[5].measured &&
                week->points[5].uploadBytes == 2);
        now = day * 3600000 - 1;
        QCOMPARE(stats.summarize(false)->firstUtcHour, day - 24);
        now += 1;
        QCOMPARE(stats.summarize(false)->firstUtcHour, day);
        store->rows[1].uploadBytes = std::numeric_limits<std::uint64_t>::max();
        QVERIFY(!stats.summarize(true));
        HourlyTrafficHistory western(store, [&] { return now; }, -5);
        QCOMPARE(western.summarize(false)->firstUtcHour, 2400u - 24 + 5);
    }

    void endHourIsStableWhenReceiptIsLostAndARealZeroIsStillMeasured() {
        struct Store final : TrafficStore {
            std::vector<TrafficWrite> writes;
            bool refusing{};
            std::optional<std::uint64_t> beginStream() override { return 11; }
            bool accumulate(const TrafficWrite& write) override {
                writes.push_back(write);
                return !refusing && writes.size() != 1;
            }
            std::optional<std::vector<TrafficHour>> readHours(std::uint64_t,
                                                              std::uint64_t) override {
                return std::vector<TrafficHour>{{9, 1, 2, false, true}, {8, 2, 3, false, true}};
            }
        };
        auto store = std::make_shared<Store>();
        std::uint64_t hour = 7;
        HourlyTrafficHistory ledger(store, [&] { return hour * 3600000; });
        ledger.observe({3, 1, 100, 10, 1000});
        QCOMPARE(store->writes.size(), 0u);
        hour = 8;
        ledger.observe({3, 2, 150, 10, 2000});
        ledger.observe({3, 2, 150, 10, 2000});
        QCOMPARE(store->writes.size(), 2u);
        QCOMPARE(store->writes[0], store->writes[1]);
        const TrafficWrite expected{11, 3, 2, {8, 50, 0, false, true}};
        QCOMPARE(store->writes[0], expected);
        hour = 9;
        ledger.observe({3, 3, 150, 10, 3000});
        QCOMPARE(store->writes.back().hour, (TrafficHour{9, 0, 0, false, true}));
        ledger.observe({3, 4, 20, 1, 4000});
        QCOMPARE(store->writes.back().hour, (TrafficHour{9, 0, 0, true, false}));
        ledger.observe({4, 1, 550, 8, 1000});
        ledger.observe({3, 6, 30, 1, 6000});
        QCOMPARE(store->writes.size(), 4u);
        store->refusing = true;
        ledger.observe({4, 2, 560, 10, 2000});
        store->refusing = false;
        ledger.observe({4, 3, 562, 11, 3000});
        QCOMPARE(store->writes.back().hour, (TrafficHour{9, 2, 1, true, true}));
        QVERIFY(!ledger.hours(8, 10));
        QVERIFY(!ledger.hours(9, 9));
        QVERIFY(!ledger.hours(1, 170));
    }

    void clearGrantsCannotCrossPagesKindsDeadlinesOrRetries() {
        struct Log final : ActivityStore, ActivityLogSource {
            int writes{};
            bool fail{};
            std::uint64_t bound{};
            bool available(ActivityCategory) const noexcept override { return true; }
            bool append(ActivityCategory, const ActivityEntry&) override { return false; }
            std::optional<std::vector<StoredActivity>> read(ActivityCategory, std::uint64_t before,
                                                            std::size_t) override {
                std::vector<StoredActivity> rows;
                if (!before)
                    rows.push_back({42, {42, ActivityOutcome::Failed, 2}});
                rows.push_back({34, {34, ActivityOutcome::Failed, 1}});
                return rows;
            }
            std::optional<std::uint64_t> eraseThrough(ActivityCategory,
                                                      std::uint64_t upper) override {
                ++writes;
                bound = upper;
                if (fail)
                    return {};
                return 2;
            }
        };
        auto storage = std::make_shared<Log>();
        ActivityJournal::Clock::time_point now{};
        ActivityJournal logs(storage, storage, true, [&] { return now; });
        using enum ActivityCategory;
        auto page = [&](auto category, std::uint64_t cursor = 0) {
            return std::get<ActivityPage>(logs.page(1, category, cursor, 1));
        };
        auto expired = page(Proxy);
        now += std::chrono::seconds(60);
        QVERIFY(std::get<ActivityError>(logs.clear(1, Proxy, expired.clearToken)) ==
                ActivityError::Invalid);
        const auto first = page(Proxy);
        QVERIFY(std::get<ActivityError>(logs.clear(1, Dns, first.clearToken)) ==
                ActivityError::Invalid);
        QVERIFY(std::get<ActivityError>(logs.clear(2, Proxy, first.clearToken)) ==
                ActivityError::Invalid);
        QCOMPARE(storage->writes, 0);
        storage->fail = true;
        QVERIFY(std::get<ActivityError>(logs.clear(1, Proxy, first.clearToken)) ==
                ActivityError::Unavailable);
        storage->fail = false;
        QVERIFY(std::get<ActivityError>(logs.clear(1, Proxy, first.clearToken)) ==
                ActivityError::Invalid);
        const auto other = page(Dns);
        const auto older = page(Proxy, first.nextCursor);
        QCOMPARE(std::get<std::uint64_t>(logs.clear(1, Proxy, older.clearToken)), 2u);
        QCOMPARE(storage->bound, 42u);
        QVERIFY(std::get<ActivityError>(logs.page(1, Proxy, first.nextCursor, 1)) ==
                ActivityError::Invalid);
        QVERIFY(std::get<ActivityError>(logs.clear(1, Proxy, older.clearToken)) ==
                ActivityError::Invalid);
        QCOMPARE(storage->writes, 2);
        QCOMPARE(std::get<std::uint64_t>(logs.clear(1, Dns, other.clearToken)), 2u);
    }

    void pagingBindsCategoryInstanceAndSizeAndDistinguishesMissingSources() {
        struct Source final : ActivityLogSource {
            bool dns{};
            bool available(ActivityCategory category) const noexcept override {
                return category == ActivityCategory::Proxy || dns;
            }
        };
        struct Storage final : ActivityStore {
            bool broken{};
            bool append(ActivityCategory, const ActivityEntry&) override { return false; }
            std::optional<std::vector<StoredActivity>>
            read(ActivityCategory category, std::uint64_t before, std::size_t limit) override {
                std::vector<StoredActivity> data;
                if (category == ActivityCategory::Proxy)
                    for (auto id = before ? before - 1 : 4; id && data.size() < limit; --id)
                        data.push_back(
                            {id,
                             {id, broken ? ActivityOutcome::Resolved : ActivityOutcome::Direct,
                              12}});
                return data;
            }
        };
        auto store = std::make_shared<Storage>();
        auto source = std::make_shared<Source>();
        ActivityJournal logs(store, source);
        using enum ActivityCategory;
        QVERIFY(!std::get<ActivityPage>(logs.page(1, Dns, 0, 2)).available);
        source->dns = true;
        const auto empty = std::get<ActivityPage>(logs.page(1, Dns, 0, 2));
        QVERIFY(empty.available && empty.entries.empty());
        const auto page = std::get<ActivityPage>(logs.page(1, Proxy, 0, 2));
        QVERIFY(page.entries.size() == 2 && page.nextCursor &&
                page.entries.back().observedAtUtcMs == 3);
        auto cursor = page.nextCursor;
        QVERIFY(std::get<ActivityError>(logs.page(1, Dns, cursor, 2)) == ActivityError::Invalid);
        QVERIFY(std::get<ActivityError>(logs.page(2, Proxy, cursor, 2)) == ActivityError::Invalid);
        QVERIFY(std::get<ActivityError>(logs.page(1, Proxy, cursor, 3)) == ActivityError::Invalid);
        const auto last = std::get<ActivityPage>(logs.page(1, Proxy, cursor, 2));
        QVERIFY(last.entries.size() == 2 && !last.nextCursor &&
                last.entries.front().observedAtUtcMs == 2);
        store->broken = true;
        QVERIFY(std::get<ActivityError>(logs.page(1, Proxy, 0, 1)) == ActivityError::Unavailable);
    }

    void missingTrafficIsDistinctFromZero() {
        ActivityHistory history;
        QVERIFY(!history.totals());
        QCOMPARE(history.recordTraffic({1, 2, 0, 0}), Accumulation::Recorded);
        QVERIFY(history.totals());
        QCOMPARE(history.totals()->uploadBytes, 0u);
    }

    void repeatedAndOverflowingDeltasDoNotChangeTotals() {
        ActivityHistory history;
        const TrafficDelta sample{1, 2, 10, 20};
        QCOMPARE(history.recordTraffic(sample), Accumulation::Recorded);
        QCOMPARE(history.recordTraffic(sample), Accumulation::DuplicateOrLate);
        const auto maximum = std::numeric_limits<std::uint64_t>::max();
        QCOMPARE(history.recordTraffic({1, 3, 1, maximum}), Accumulation::Overflow);
        QCOMPARE(history.totals()->uploadBytes, 10u);
        QCOMPARE(history.totals()->downloadBytes, 20u);
    }
};

QTEST_APPLESS_MAIN(ActivityHistoryTests)
#include "activity-history.unit-tests.moc"
