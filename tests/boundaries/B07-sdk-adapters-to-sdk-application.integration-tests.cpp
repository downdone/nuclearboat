// B07-4、B07-5、B07-8 · 区分提交结论与系统归还事实，验证独立活动端口。
// CTest 使用受控观察值，不启动外部进程或访问系统设置。
#include "local-storage.hpp"
#include "proxy-core.hpp"
#include "selected-import-files.hpp"
#include "sqlite-activity-store.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include "sqlite-traffic-store.hpp"
#include "system-proxy-lease.hpp"
#include <QTemporaryDir>
#include <fstream>
#include <vector>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;

class AdapterPortTests : public QObject {
    Q_OBJECT
private slots:
    void trafficPortSeparatesMissingSamplesFromMeasuredZeroAndActivity() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path activityFile = temp.filePath("activity.sqlite").toStdWString();
        const std::filesystem::path trafficFile = temp.filePath("traffic.sqlite").toStdWString();
        SqliteActivityStore activity(activityFile);
        QVERIFY(
            activity.append(ActivityCategory::Dns, {1700000000000, ActivityOutcome::Resolved, 1}));
        SqliteTrafficStore adapter(trafficFile);
        TrafficStore& traffic = adapter;
        const auto stream = traffic.beginStream();
        QVERIFY(stream);
        const TrafficWrite write{*stream, 3, 1, {20, 50, 7, false, true}};
        QVERIFY(traffic.accumulate(write) && traffic.accumulate(write));
        QVERIFY(traffic.accumulate({*stream, 3, 2, {20, 0, 0, true, false}}));
        QVERIFY(traffic.accumulate({*stream, 3, 3, {21, 0, 0, true, false}}));
        QVERIFY(traffic.accumulate({*stream, 4, 1, {23, 0, 0, false, true}}));
        QVERIFY(!SqliteTrafficStore(activityFile).beginStream());
        QVERIFY(!SqliteActivityStore(trafficFile).eraseThrough(ActivityCategory::Dns, 1));
        const auto logs = activity.read(ActivityCategory::Dns, 0, 10);
        QVERIFY(logs && logs->size() == 1);
        QVERIFY(activity.eraseThrough(ActivityCategory::Dns, logs->front().id) == 1);
        const std::vector<TrafficHour> expected{
            {20, 50, 7, true, true}, {21, 0, 0, true, false}, {23, 0, 0, false, true}};
        QVERIFY(traffic.readHours(20, 24) == expected);
    }

    void activityPortIsIsolatedFromCatalogAndPreferences() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path catalogFile = temp.filePath("catalog.sqlite").toStdWString();
        const std::filesystem::path activityFile = temp.filePath("activity.sqlite").toStdWString();
        SqliteCatalogStore catalog(catalogFile);
        QVERIFY(catalog.readCatalog());
        const LocalCatalog existing{{2, 2}, {{2, "example.invalid", 80, "test"}}, 2};
        QCOMPARE(catalog.saveCatalog({"first", {1, 1}, existing.versions}, existing),
                 CommitState::Committed);
        const auto preferences = SqlitePreferenceStore(catalogFile).readPreferences();
        QVERIFY(preferences);

        SqliteActivityStore adapter(activityFile);
        ActivityStore& activity = adapter;
        const ActivityEntry entry{1700000000000, ActivityOutcome::Proxied, 9};
        QVERIFY(activity.append(ActivityCategory::Proxy, entry));
        const auto page = activity.read(ActivityCategory::Proxy, 0, 10);
        QVERIFY(page && page->size() == 1 && page->front().entry == entry);
        const auto empty = activity.read(ActivityCategory::Dns, 0, 10);
        QVERIFY(empty && empty->empty());
        const ActivityEntry lookup{1700000000001, ActivityOutcome::Resolved, 1};
        QVERIFY(activity.append(ActivityCategory::Dns, lookup));
        QVERIFY(activity.append(ActivityCategory::Proxy, entry));
        QVERIFY(activity.eraseThrough(ActivityCategory::Proxy, page->front().id) == 1);

        // 即使装配时误传路径，两个库也必须相互拒绝，不能靠补建表掩盖错误。
        SqliteActivityStore wrongPath(catalogFile);
        ActivityStore& misplaced = wrongPath;
        QVERIFY(!misplaced.read(ActivityCategory::Proxy, 0, 10));
        QVERIFY(!misplaced.append(ActivityCategory::Proxy, entry));
        QVERIFY(!misplaced.eraseThrough(ActivityCategory::Proxy, 3));
        QVERIFY(!SqliteCatalogStore(activityFile).readCatalog());
        QVERIFY(!SqlitePreferenceStore(activityFile).readPreferences());
        QVERIFY(SqliteCatalogStore(catalogFile).readCatalog() == existing);
        const auto receipt = catalog.inspectCommit("first");
        QVERIFY(receipt && receipt->state == CommitState::Committed);
        QVERIFY(SqlitePreferenceStore(catalogFile).readPreferences() == preferences);
        const auto reopened =
            SqliteActivityStore(activityFile).read(ActivityCategory::Proxy, 0, 10);
        QVERIFY(reopened && reopened->size() == 1 && reopened->front().id == 3 &&
                reopened->front().entry == entry);
        const auto dns = activity.read(ActivityCategory::Dns, 0, 10);
        QVERIFY(dns && dns->size() == 1 && dns->front().entry == lookup);
    }

    void readThroughApplicationPortConsumesOnlyMatchingGrant() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path file = temp.filePath("local.json").toStdWString();
        QVERIFY(std::ofstream(file, std::ios::binary) << "[]");
        SelectedImportFiles adapter;
        auto token = adapter.authorize(file, 19, ImportFilePurpose::NodeList,
                                       std::chrono::steady_clock::now() + std::chrono::seconds(60));
        QVERIFY(token);
        LocalFileReader& reader = adapter;
        QCOMPARE(std::get<ReadFailure>(
                     reader.readFile({*token, 19, ImportFilePurpose::RoutingProfile}, {})),
                 ReadFailure::Unauthorized);
        const AuthorizedFileRead read{*token, 19, ImportFilePurpose::NodeList};
        QCOMPARE(std::get<std::string>(reader.readFile(read, {})), std::string("[]"));
        QCOMPARE(std::get<ReadFailure>(reader.readFile(read, {})), ReadFailure::Unauthorized);
    }

    void coreExitDoesNotResolveLeaseOrStorage() {
        CoreObservation process{true, true, true};
        RecoveryEvidence evidence{LeasePhase::Held, SettingsMatch::Planned,
                                  EndpointReference::Present, true, false};
        ProxyCoreInspection processInspection(process);
        SystemProxyInspection leaseInspection(evidence);
        LocalCommitInspection commitInspection({"change", {3, 5}, {4, 5}, std::nullopt});
        const ProxyCorePort& core = processInspection;
        const SystemProxyLease& lease = leaseInspection;
        const ProxyCatalogStore& store = commitInspection;
        QCOMPARE(core.inspectCore(), CoreState::Idle);
        QVERIFY(!lease.inspectLease().settled);
        QCOMPARE(lease.inspectLease().endpointReference, EndpointReference::Present);
        QCOMPARE(store.inspectCommit("change")->state, CommitState::Unknown);
        QVERIFY(!store.inspectCommit("other"));
    }
};

QTEST_APPLESS_MAIN(AdapterPortTests)
#include "B07-sdk-adapters-to-sdk-application.integration-tests.moc"
