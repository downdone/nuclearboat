// U24 · 队满不覆盖旧值，拒绝无效标识，恢复事件无伪造请求。
// 验证　CTest · diagnostics.unit-tests
#include "diagnostics.hpp"
#include "diagnostic-file.hpp"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <stdexcept>
#include <type_traits>

using namespace nuclearboat::foundation;
using namespace std::chrono_literals;

namespace {
struct FailingOutput final : DiagnosticOutput {
    unsigned attempts{};
    bool write(std::string_view) override {
        if (++attempts == 1) {
            return false;
        }
        throw std::system_error(std::make_error_code(std::errc::no_space_on_device));
    }
};

QByteArray readFile(const QString& name) {
    QFile file(name);
    return file.open(QFile::ReadOnly) ? file.readAll() : QByteArray{};
}
} // namespace

class DiagnosticTests final : public QObject {
    Q_OBJECT

private slots:
    void limitedAndOwned() {
        DiagnosticBuffer buffer(1);
        DiagnosticEvent event{3, {ErrorCode::LeaseUnknown, FailureStage::Recovery}};
        buffer.record(event);
        event.operationId = 4;
        buffer.record(event);
        QCOMPARE(buffer.dropped(), 1u);
        auto first = buffer.take();
        QVERIFY(first && first->operationId == 3 && !first->requestId);
        buffer.record(event);
        auto next = buffer.take();
        QVERIFY(next && next->operationId == 4);
        QVERIFY(!buffer.take());
    }

    void rejectsInvalidInput() {
        DiagnosticBuffer buffer(1);
        buffer.record({0, {ErrorCode::Internal, FailureStage::Dispatch}});
        buffer.record({1, {ErrorCode::Internal, FailureStage::Dispatch}, 0});
        QVERIFY(!buffer.take());
        QCOMPARE(buffer.dropped(), 2u);
    }

    void elapsedIsIndependentOfWallClock() {
        const std::chrono::steady_clock::time_point start{};
        const std::chrono::system_clock::time_point wall{};
        DiagnosticBuffer buffer(2);
        DiagnosticEvent event{9, {ErrorCode::CoreNotReady, FailureStage::Startup}, 12};
        event.stamp(start, start + 125ms, wall + 10s);
        buffer.record(event);
        event.failure = {ErrorCode::LeaseUnknown, FailureStage::Recovery};
        event.stamp(start, start + 200ms, wall - 2s);
        buffer.record(event);
        const auto first = buffer.take();
        const auto last = buffer.take();
        QVERIFY(first && last && first->operationId == last->operationId);
        QVERIFY(first->requestId == last->requestId && first->occurredAt > last->occurredAt);
        QCOMPARE(first->elapsed.count(), 125);
        QCOMPARE(last->elapsed.count(), 200);
        event.stamp(start, start - 1ms, wall);
        buffer.record(event);
        QCOMPARE(buffer.dropped(), 1u);
    }

    void onlyAllowedFieldsReachFile() {
        static_assert(std::is_trivially_copyable_v<DiagnosticEvent>);
        static_assert(!std::is_assignable_v<decltype(DiagnosticEvent::leaseId)&, std::string>);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto name = root.filePath("test.log");
        const QList<QByteArray> secrets{
            "fake-token-495211", "https://example.invalid/s?credential=never-log",
            "exception-with-secret", R"(C:\private\example-sample.db)", QByteArray(1024, 'Z')};
        DiagnosticBuffer buffer(2);
        for (const auto& secret : secrets) {
            try {
                throw std::runtime_error(secret.toStdString());
            } catch (...) {
                DiagnosticEvent event{15, {ErrorCode::Internal, FailureStage::Recovery}};
                event.leaseId = 72;
                event.origin = DiagnosticOrigin::Recovery;
                buffer.record(event);
            }
            const auto saved = buffer.take();
            QVERIFY(saved && saved->leaseId == 72 && !saved->requestId && !saved->changeId);
            const QByteArray bytes(reinterpret_cast<const char*>(&*saved), sizeof(*saved));
            for (const auto& sample : secrets) {
                QVERIFY(!bytes.contains(sample));
            }
            buffer.record(*saved);
            DiagnosticFile output(std::filesystem::path(name.toStdWString()));
            QVERIFY(buffer.drainOne(output));
        }
        QCOMPARE(buffer.dropped(), 0u);
        const auto bytes = readFile(name);
        QCOMPARE(bytes.count("operationId=15 leaseId=72"), secrets.size());
        QVERIFY(!bytes.contains("requestId=") && !bytes.contains("changeId="));
        for (const auto& sample : secrets) {
            QVERIFY(!bytes.contains(sample));
        }
    }

    void rotatesOnlyAtByteLimit() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto name = root.filePath("diagnostic.log");
        const auto path = std::filesystem::path(name.toStdWString());
        DiagnosticFile file(path, 6);
        QVERIFY(file.write("ab"));
        QVERIFY(file.write("cd"));
        QVERIFY(!file.write("123456"));
        QCOMPARE(readFile(name), QByteArray("ab\ncd\n"));
        QVERIFY(!QFile::exists(name + ".1"));
        QVERIFY(file.write("efghi"));
        QCOMPARE(readFile(name + ".1"), QByteArray("ab\ncd\n"));
        QVERIFY(file.write("jk"));
        QCOMPARE(readFile(name + ".1"), QByteArray("efghi\n"));
        QCOMPARE(readFile(name), QByteArray("jk\n"));
        QVERIFY(!DiagnosticFile(path / "missing" / "child").write("x"));
        const auto blocked = root.filePath("blocked");
        QVERIFY(QDir().mkdir(blocked + ".1"));
        DiagnosticFile unavailable(std::filesystem::path(blocked.toStdWString()), 2);
        QVERIFY(unavailable.write("a"));
        QVERIFY(!unavailable.write("b"));
        QCOMPARE(readFile(blocked), QByteArray("a\n"));
        QVERIFY(QDir(blocked + ".1").exists());
    }

    void noRecursiveWritesOnDiskFull() {
        DiagnosticBuffer buffer(2);
        FailingOutput output;
        buffer.record({31, {ErrorCode::LeaseUnknown, FailureStage::Recovery}});
        buffer.record({32, {ErrorCode::CoreNotReady, FailureStage::Startup}});
        {
            DiagnosticWriter writer(buffer, output);
        }
        QVERIFY(!buffer.take());
        QCOMPARE(buffer.dropped(), 2u);
        QCOMPARE(output.attempts, 2u);
    }
};

QTEST_APPLESS_MAIN(DiagnosticTests)
#include "diagnostics.unit-tests.moc"
