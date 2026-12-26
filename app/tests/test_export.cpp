#include "DiagramExport.h"
#include "NodeVisuals.h"
#include "UiStyle.h"
#include <gtest/gtest.h>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGraphicsScene>
#include <QImageReader>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QTemporaryDir>

// ============================================================================
// Exporting a diagram as a picture
//
// A PNG is drawn at twice the diagram's size, but never larger than 64
// megapixels nor 32,000 pixels a side: at 2x a very large diagram took
// gigabytes and minutes, with the window frozen.
// ============================================================================

namespace ui::export_tests {

    void ensureApplication() {
        if (QCoreApplication::instance()) return;
        static int argc = 1;
        static char name[] = "app_logic_tests";
        static char* argv[] = { name, nullptr };
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static QApplication app(argc, argv);
    }

    // A scene whose items span width x height.
    QSize exported(double width, double height, qint64* ms = nullptr) {
        ensureApplication();
        QGraphicsScene scene;
        scene.addRect(0, 0, 50, 30);
        scene.addRect(width - 50, height - 30, 50, 30);
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath(QStringLiteral("esquema.png"));
        QElapsedTimer timer;
        timer.start();
        EXPECT_TRUE(exporting::writeImage(path, &scene));
        if (ms) *ms = timer.elapsed();
        return QImageReader(path).size();
    }

    TEST(ExportImage, AnOrdinaryDiagramIsDrawnAtTwiceItsSize) {
        const QSize size = exported(1000, 600);
        // 24 of margin each side (and the outline's half pixel).
        EXPECT_NEAR(size.width(), 2 * (1000 + 48), 4);
        EXPECT_NEAR(size.height(), 2 * (600 + 48), 4);
    }

    TEST(ExportImage, AVeryLargeDiagramIsKeptWithinBounds) {
        qint64 ms = 0;
        const QSize size = exported(40000, 20000, &ms);
        ASSERT_FALSE(size.isEmpty());
        EXPECT_LE(double(size.width()) * size.height(), 64.0e6 * 1.001);
        EXPECT_LE(size.width(), 32000);
        EXPECT_LE(size.height(), 32000);
        EXPECT_NEAR(double(size.width()) / size.height(), 40048.0 / 20048.0, 0.01) << "not stretched";
        EXPECT_LT(ms, 60000) << "it used to take minutes";
    }

    TEST(ExportImage, AVeryLongDiagramKeepsItsSideWithinBounds) {
        const QSize size = exported(100000, 300);
        EXPECT_LE(size.width(), 32000);
        EXPECT_GT(size.height(), 0);
    }

} // namespace ui::export_tests

// ============================================================================
// The header of a right-click menu names the box, or the boxes at the ends of
// a connection or an equivalence: shown as typed, never as HTML.
// ============================================================================

namespace ui::export_tests {

    TEST(MenuHeader, NamesAreShownAsTyped) {
        ensureApplication();
        QMenu menu;
        style::addMenuHeader(&menu, QPixmap(), QStringLiteral("<b>UE 12</b>"),
            QStringLiteral("<img src=\"x.png\">  →  UE 3"));
        const QList<QLabel*> labels = menu.findChildren<QLabel*>();
        ASSERT_EQ(labels.size(), 2);
        for (const QLabel* label : labels) EXPECT_EQ(label->textFormat(), Qt::PlainText) << label->text().toStdString();
    }

} // namespace ui::export_tests

// ============================================================================
// A box's label is the first 2,000 characters of its name: a very long name
// (from a file or the clipboard) froze the window while one word of it was
// broken into lines (100,000 letters took over a minute).
// ============================================================================

namespace ui::export_tests {

    TEST(BoxLabel, AVeryLongNameIsDrawnQuickly) {
        ensureApplication();
        hypergraph_logic::NodeAttributes a(std::string(200000, 'W'));
        const QRectF box(0, 0, 120, 60);
        QImage image(200, 100, QImage::Format_ARGB32);
        QElapsedTimer t;
        t.start();
        QPainter painter(&image);
        node_visuals::paintNode(&painter, a, box);
        painter.end();
        const double scroll = node_visuals::maxLabelScroll(a, box);
        EXPECT_LT(t.elapsed(), 3000);
        EXPECT_GT(scroll, 0.0); // still scrollable: the part shown is long
        EXPECT_EQ(a.name.size(), 200000u); // the name itself is kept whole
    }

} // namespace ui::export_tests

namespace ui::export_tests {

    // A name with "%1" or "%2" in it keeps it: the number goes after it, in
    // brackets, and nowhere else.
    TEST(ExportNames, NumberedNamesKeepTheName) {
        EXPECT_EQ(exporting::numberedName(QStringLiteral("Proyecto"), 2), QStringLiteral("Proyecto (2)"));
        EXPECT_EQ(exporting::numberedName(QStringLiteral("Al 100%1"), 2), QStringLiteral("Al 100%1 (2)"));
        EXPECT_EQ(exporting::numberedName(QStringLiteral("Paso %2"), 3), QStringLiteral("Paso %2 (3)"));
    }

    // Windows' device names are no file: "CON.png" or "NUL" would write to the
    // device (nothing on disk) or fail. They get a mark, in any letter case and
    // with any extension; names that only contain them are left alone.
    TEST(ExportNames, DeviceNamesAreNotUsedAsFileNames) {
        for (const char* device : { "CON", "con", "PRN", "AUX", "NUL", "Nul", "COM1", "com9", "LPT1", "lpt9", "CON.v2", "NUL ." })
            EXPECT_NE(exporting::safeFileName(QString::fromLatin1(device)).section('.', 0, 0).trimmed().toUpper(),
                QString::fromLatin1(device).section('.', 0, 0).trimmed().toUpper()) << device;
        EXPECT_EQ(exporting::safeFileName(QStringLiteral("Contexto")), QStringLiteral("Contexto"));
        EXPECT_EQ(exporting::safeFileName(QStringLiteral("COM10")), QStringLiteral("COM10"));
        EXPECT_EQ(exporting::safeFileName(QStringLiteral("Auxiliar")), QStringLiteral("Auxiliar"));
        EXPECT_EQ(exporting::safeFileName(QStringLiteral("CON")), QStringLiteral("CON_"));
    }

    // A file is named after its diagram or project, but systems refuse a file
    // name over 255 characters: a longer name made the export fail. It is cut,
    // and its picture is written.
    TEST(ExportNames, ALongNameStillGivesAFile) {
        ensureApplication();
        const QString name(400, QLatin1Char('W'));
        const QString file = exporting::safeFileName(name);
        EXPECT_LE(file.size(), exporting::MAX_FILE_NAME);
        EXPECT_TRUE(file.startsWith(QStringLiteral("WWW")));
        EXPECT_EQ(exporting::safeFileName(QStringLiteral("Corte A")), QStringLiteral("Corte A"));

        QTemporaryDir dir;
        QGraphicsScene scene;
        scene.addRect(0, 0, 50, 30);
        EXPECT_TRUE(exporting::writeImage(QDir(dir.path()).filePath(
            exporting::numberedName(file, 12) + QStringLiteral(".png")), &scene));
    }

} // namespace ui::export_tests
