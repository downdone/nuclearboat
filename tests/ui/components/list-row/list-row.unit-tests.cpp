// U09-1–3 · list-row　核对逻辑矩形和纯文本绘制，使用当前字体与内存画布。
// 验证　CTest 运行 list-row.unit-tests.cpp 对应目标。
#include "list-row.hpp"

#include <QFontDatabase>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QtTest/QTest>

using namespace nuclearboat::ui::components;

class ListRowTests final : public QObject {
    Q_OBJECT

private slots:
    void measure_keepsDisjointActions_atBothEdgesOfTrailingSlot() {
        const auto row = ListRowLayout::measure(456, 100, true);
        QCOMPARE(ListRowLayout::height, 38);
        QCOMPARE(row.icon, QRect(11, 9, 19, 19));
        QCOMPARE(row.title, QRect(41, 3, 309, 17));
        QCOMPARE(row.subtitle, QRect(41, 20, 309, 14));
        QCOMPARE(row.focus, QRect(1, 1, 454, 36));
        QCOMPARE(row.trailing, QRect(356, 0, 100, 38));
        const auto leading = row.leadingArea();
        QVERIFY(leading.contains(row.icon));
        QVERIFY(leading.contains(row.title));
        QVERIFY(leading.contains(row.subtitle));
        QVERIFY(!leading.intersects(row.trailing));
        QCOMPARE(leading.united(row.trailing), QRect(0, 0, 456, 38));
        for (int x : {355, 356}) {
            const QPoint hit(x, 19);
            QCOMPARE(leading.contains(hit), x == 355);
            QCOMPARE(row.trailing.contains(hit), x == 356);
        }
    }

    void drawText_elidesLongUnicodeAtEachFontSize_data() {
        QTest::addColumn<qreal>("scale");
        QTest::newRow("100%") << 1.0;
        QTest::newRow("125%") << 1.25;
        QTest::newRow("150%") << 1.5;
        QTest::newRow("200%") << 2.0;
    }

    void drawText_elidesLongUnicodeAtEachFontSize() {
        QFETCH(qreal, scale);
        const auto row = ListRowLayout::measure(456, 100, true);
        const auto name = QStringLiteral("東京 · Montréal <A&B> ").repeated(12);
        const auto detail = QStringLiteral("VLESS · WebSocket · 传输层安全 ").repeated(10);
        const auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        QImage painted(qCeil(456 * scale), qCeil(38 * scale), QImage::Format_ARGB32_Premultiplied);
        painted.setDevicePixelRatio(scale);
        painted.fill(Qt::transparent);
        QImage expected = painted;
        {
            QPainter painter(&painted);
            painter.setFont(font);
            row.drawText(painter, name, detail, true);
            QCOMPARE(painter.font().pixelSize(), font.pixelSize());
        }
        QVERIFY(painted != expected);
        // 用固定的逻辑边界和字号绘制对照。只放大画布，正文、尾部及间距不能再乘一次比例。
        {
            QPainter painter(&expected);
            auto draw = [&](const QRect& box, const QString& text, int pixels, QColor color) {
                auto lineFont = font;
                lineFont.setPixelSize(pixels);
                const QFontMetrics metrics(lineFont, &expected);
                const QString visible = metrics.elidedText(text, Qt::ElideRight, box.width());
                QVERIFY(!visible.isEmpty() && visible.size() < text.size());
                QVERIFY(metrics.horizontalAdvance(visible) <= box.width());
                painter.setFont(lineFont);
                painter.setPen(color);
                painter.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, visible);
            };
            draw({41, 3, 309, 17}, name, 14, QColor("#edeff2"));
            draw({41, 20, 309, 14}, detail, 11, QColor("#9ba4b1"));
        }
        QCOMPARE(painted, expected);
    }

    void drawText_centersLiteralName_whenSubtitleIsAbsent() {
        const auto row = ListRowLayout::measure(360, 60, false);
        QVERIFY(row.subtitle.isEmpty());
        QCOMPARE(row.title.center().y(), row.trailing.center().y());
        const QString name = QStringLiteral("<b>Node</b> &Test && A");
        QImage painted(360, ListRowLayout::height, QImage::Format_ARGB32_Premultiplied);
        painted.fill(Qt::transparent);
        QImage expected = painted;
        {
            QPainter painter(&painted);
            row.drawText(painter, name, {}, true);
        }
        QVERIFY(painted != expected);
        // 同一设备上用原始字符串绘制对照，避免把系统字体差异固化到参考图。
        {
            QPainter painter(&expected);
            auto font = painter.font();
            font.setPixelSize(14);
            painter.setFont(font);
            painter.setPen(QColor("#edeff2"));
            painter.drawText(row.title, Qt::AlignLeft | Qt::AlignVCenter, name);
        }
        QCOMPARE(painted, expected);
    }
};

QTEST_MAIN(ListRowTests)
#include "list-row.unit-tests.moc"
