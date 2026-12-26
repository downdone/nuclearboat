// E2E-01、E2E-13、E2E-16 · 只保存固定样例窗口。每张原图都和本轮测试报告绑定。
// 验证　Qt Test 读回像素，tools/export-desktop-screenshots.ps1 在交付前核验 SHA-256。
#pragma once
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>

namespace nuclearboat::tests {
[[nodiscard]] inline bool recordScreenshot(const QString& relativeName, const QImage& image) {
    const QDir root(QCoreApplication::applicationDirPath() + "/../tests/results/desktop-visual");
    QFile file(root.filePath(relativeName));
    if (image.isNull() || !root.mkpath(QFileInfo(file).path()) ||
        !image.save(file.fileName(), "PNG") || !file.open(QIODevice::ReadOnly))
        return false;
    const auto bytes = file.readAll();
    if (QImage::fromData(bytes, "PNG").convertToFormat(QImage::Format_ARGB32) != image)
        return false;
    const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    qInfo().noquote() << "PNG" << relativeName << digest;
    return true;
}
} // namespace nuclearboat::tests
