// M05 · 离线文章只呈现内嵌正文。链接保留文字，不建立资源访问路径。
// 验证　U05、I2、B01
#include "reference-reader.hpp"
#include "desktop-theme.hpp"
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextTable>
#include <QUrl>
namespace nuclearboat::ui::containers {
ReferenceReader::ReferenceReader(const QString& title, QString markdown) {
    setObjectName("referenceReader");
    setAccessibleName(title);
    setReadOnly(true);
    setAcceptDrops(false);
    setContextMenuPolicy(Qt::NoContextMenu);
    setTextInteractionFlags(Qt::TextSelectableByKeyboard | Qt::TextSelectableByMouse);
    setTabChangesFocus(true);
    setStyleSheet(
        QStringLiteral(
            "QTextEdit{background:%1;color:%2;border:none;border-radius:8px;"
            "padding:5px 8px;font-size:14px;selection-background-color:%3;}"
            "QScrollBar:vertical{background:%4;width:7px;}"
            "QScrollBar::handle:vertical{background:%5;border-radius:3px;min-height:28px;}"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:%4;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}")
            .arg(theme::surface(), theme::text(), theme::highlight(), theme::canvas(),
                 theme::thumb()));
    document()->setDocumentMargin(13);
    markdown.replace(QRegularExpression(QStringLiteral(R"(!?\[([^\]]*)\]\([^)]*\))")),
                     QStringLiteral("\\1"));
    document()->setMarkdown(markdown,
                            QTextDocument::MarkdownFeatures{QTextDocument::MarkdownDialectGitHub} |
                                QTextDocument::MarkdownNoHTML);
    // 默认一级标题是正文的两倍，窄窗口会只把版本号挤到下一行。
    QTextCursor change(document());
    change.beginEditBlock();
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        change.setPosition(block.position());
        auto format = block.blockFormat();
        const int level = format.headingLevel();
        if (!change.currentTable()) {
            format.setLineHeight(122, QTextBlockFormat::ProportionalHeight);
            if (level)
                format.setTopMargin(block.position() ? 16 : 0);
            change.setBlockFormat(format);
        }
        if (level) {
            change.select(QTextCursor::BlockUnderCursor);
            QTextCharFormat heading;
            heading.setProperty(QTextFormat::FontPixelSize, level == 1 ? 20 : 16);
            // Markdown 标题带有相对字号调整。替换该格式才能使像素字号生效。
            heading.setFontWeight(QFont::DemiBold);
            change.setCharFormat(heading);
        }
    }
    change.endEditBlock();
    moveCursor(QTextCursor::Start);
}

QVariant ReferenceReader::loadResource(int, const QUrl&) {
    return {};
}
} // namespace nuclearboat::ui::containers
