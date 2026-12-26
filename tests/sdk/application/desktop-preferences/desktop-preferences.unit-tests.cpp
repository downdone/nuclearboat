// U28 · 仅按已确认的偏好版本校验回读，不隐式改变运行计划。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "desktop-preferences.hpp"

#include <QtTest/QTest>

using namespace nuclearboat::sdk::application;

class DesktopPreferencesTests : public QObject {
    Q_OBJECT
private slots:
    void staleProbeConfirmationCannotChangeTheNextMethod() {
        PreferenceSnapshot state{4, {}};
        auto next = state.values;
        next.probeMethod = ProbeMethod::Icmp;
        const auto pending = preparePreferences(state, 4, next);
        QVERIFY(pending);
        QVERIFY(!confirmPreferences(state, *pending, {4, next}));
        QCOMPARE(state.values.probeMethod, ProbeMethod::Tcp);
        QVERIFY(confirmPreferences(state, *pending, *pending));
        next.probeMethod = ProbeMethod::Http;
        const auto http = preparePreferences(state, 5, next);
        QVERIFY(http && !confirmPreferences(state, *http, *pending));
        QCOMPARE(state.values.probeMethod, ProbeMethod::Icmp);
    }

    void retentionConfirmsOnlyTheExactValueAndRevision() {
        PreferenceSnapshot current{1, {}};
        current.values.subscriptionUpdate = UpdateFrequency::Weekly;
        for (auto choice : {LogRetention::Hours24, LogRetention::Days7, LogRetention::Days30,
                            LogRetention::Off}) {
            const auto before = current;
            auto proposed = current.values;
            proposed.logRetention = choice;
            const auto pending = preparePreferences(current, current.preferenceRevision, proposed);
            QVERIFY(pending);
            auto wrong = *pending;
            wrong.values.logRetention = before.values.logRetention;
            QVERIFY(!confirmPreferences(current, *pending, wrong));
            QVERIFY(current == before);
            QVERIFY(confirmPreferences(current, *pending, *pending));
            QVERIFY(current.values == proposed);
        }
    }

    void independentSwitchesRequireAnExactReadback() {
        PreferenceSnapshot state{1, {}};
        state.values.profileUpdate = UpdateFrequency::Hours6;
        for (auto field : {&PreferenceValues::vpnReminder, &PreferenceValues::gentlePolicy,
                           &PreferenceValues::excludeRoute}) {
            const auto before = state;
            auto next = state.values;
            next.*field = !(next.*field);
            auto change = preparePreferences(state, state.preferenceRevision, next);
            QVERIFY(change);
            auto stale = *change;
            stale.values.profileUpdate = UpdateFrequency::Daily;
            QVERIFY(!confirmPreferences(state, *change, stale));
            QVERIFY(state == before);
            QVERIFY(confirmPreferences(state, *change, *change));
            QVERIFY(state.values == next);
        }
    }
    void validateFrequencyEditsAndRejectWrongReadback() {
        PreferenceSnapshot current{1, {}};
        for (auto member : {&PreferenceValues::profileUpdate, &PreferenceValues::subscriptionUpdate,
                            &PreferenceValues::regionDatabaseUpdate}) {
            auto invalid = current.values;
            invalid.*member = static_cast<UpdateFrequency>(-1);
            QVERIFY(!preparePreferences(current, current.preferenceRevision, invalid));
            for (auto value : {UpdateFrequency::Hours6, UpdateFrequency::Daily,
                               UpdateFrequency::Weekly, UpdateFrequency::Manual}) {
                const auto before = current;
                auto edited = before.values;
                edited.*member = value;
                auto pending = preparePreferences(current, current.preferenceRevision, edited);
                QVERIFY(pending);
                QVERIFY(!confirmPreferences(current, *pending,
                                            {pending->preferenceRevision, before.values}));
                QVERIFY(current == before);
                QVERIFY(confirmPreferences(current, *pending, *pending));
                QVERIFY(current.values == edited);
            }
        }
    }

    void languageSwitchPreservesUnrelatedPreferences() {
        PreferenceSnapshot prior{1, {}};
        prior.values.language = Language::Default;
        prior.values.profileUpdate = UpdateFrequency::Weekly;
        auto value = prior.values;
        value.language = Language::English;
        QVERIFY(!preparePreferences({}, 0, value));
        auto pending = preparePreferences(prior, 1, value);
        QVERIFY(pending && confirmPreferences(prior, *pending, *pending));
        QCOMPARE(prior.values.profileUpdate, UpdateFrequency::Weekly);
        value.language = static_cast<Language>(-1);
        QVERIFY(!preparePreferences(prior, 2, value));
        value.language = Language::Default;
        value.regionDatabaseUpdate = static_cast<UpdateFrequency>(4);
        QVERIFY(!preparePreferences(prior, 2, value));
    }
    void readbackMustMatchPendingValuesAndVersion() {
        PreferenceSnapshot current{5, {Language::Default, ProbeMethod::Http, LogRetention::Off}};
        auto proposed = current.values;
        proposed.probeMethod = ProbeMethod::Tcp;
        const auto pending = preparePreferences(current, 5, proposed);
        QVERIFY(pending);
        QVERIFY(!confirmPreferences(current, *pending, {6, current.values}));
        QCOMPARE(current.values.probeMethod, ProbeMethod::Http);
        QVERIFY(confirmPreferences(current, *pending, *pending));
        QCOMPARE(current.preferenceRevision, 6u);
        QVERIFY(!confirmPreferences(current, *pending, *pending));
        QVERIFY(!preparePreferences(current, 5, proposed));
        proposed.logRetention = static_cast<LogRetention>(100);
        QVERIFY(!preparePreferences(current, 6, proposed));
    }
};

QTEST_APPLESS_MAIN(DesktopPreferencesTests)
#include "desktop-preferences.unit-tests.moc"
