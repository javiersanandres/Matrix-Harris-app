#include "DiagramExport.h"
#include "NodeItem.h"
#include "Translation.h"
#include "UiStyle.h"

#include <QApplication>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QImage>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace ui::exporting {

    namespace {

        // While pictured, a box's long text shows from its top, as in a new
        // window, not wherever the user scrolled it on screen; afterwards it
        // is put back as it was.
        class TextsFromTheTop {
        public:
            explicit TextsFromTheTop(QGraphicsScene* scene) {
                if (!scene) return;
                for (QGraphicsItem* i : scene->items())
                    if (auto* node = dynamic_cast<NodeItem*>(i); node && node->labelScroll() != 0.0) {
                        scrolled_.emplace_back(node, node->labelScroll());
                        node->setLabelScroll(0.0);
                    }
            }
            ~TextsFromTheTop() {
                for (auto [node, scroll] : scrolled_) node->setLabelScroll(scroll);
            }
            TextsFromTheTop(const TextsFromTheTop&) = delete;
            TextsFromTheTop& operator=(const TextsFromTheTop&) = delete;
        private:
            std::vector<std::pair<NodeItem*, double>> scrolled_;
        };


        // Everything on a PDF page is laid out in points (1/72 inch).
        constexpr double MARGIN = 40.0;
        constexpr double HEADER = 62.0;  // title, project name and accent rule
        constexpr double FOOTER = 26.0;

        // Largest PNG written: 64 megapixels (256 MB while it is drawn), and no side
        // over 32,000 pixels, where many image viewers and editors stop.
        constexpr double MAX_IMAGE_PIXELS = 64.0e6;
        constexpr double MAX_IMAGE_SIDE = 32000.0;

        // Room kept around a diagram's items so nothing touches the border.
        QRectF sourceRect(QGraphicsScene* scene) {
            return scene->itemsBoundingRect().adjusted(-24, -24, 24, 24);
        }

        QPageLayout layoutFor(QGraphicsScene* scene) {
            // Landscape for drawings wider than tall, portrait otherwise.
            const bool wide = scene && !scene->items().isEmpty()
                && sourceRect(scene).width() > sourceRect(scene).height();
            return QPageLayout(QPageSize(QPageSize::A4),
                wide ? QPageLayout::Landscape : QPageLayout::Portrait, QMarginsF(0, 0, 0, 0));
        }

        QFont font(double points, bool bold = false, bool italic = false) {
            QFont f = QApplication::font();
            f.setPointSizeF(points);
            f.setBold(bold);
            f.setItalic(italic);
            return f;
        }

        void paintPage(QPainter& p, const QSizeF& page, const Page& content,
            const QString& project_name, int number, int total)
        {
            const double width = page.width() - 2 * MARGIN;

            // Header: diagram name, project name, short accent rule.
            p.setPen(style::palette::ink);
            p.setFont(font(18, true));
            p.drawText(QRectF(MARGIN, MARGIN, width, 26), Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetricsF(p.font()).elidedText(style::shownName(content.title, style::SHOWN_NAME_IN_TIP),
                    Qt::ElideRight, width));
            p.setPen(style::palette::muted);
            p.setFont(font(9));
            p.drawText(QRectF(MARGIN, MARGIN + 28, width, 14), Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetricsF(p.font()).elidedText(style::shownName(project_name, style::SHOWN_NAME_IN_TIP),
                    Qt::ElideRight, width));
            QLinearGradient rule(MARGIN, 0, MARGIN + 64, 0);
            rule.setColorAt(0, style::palette::accent);
            rule.setColorAt(1, style::palette::violet);
            p.setPen(Qt::NoPen);
            p.setBrush(rule);
            p.drawRoundedRect(QRectF(MARGIN, MARGIN + 48, 64, 3), 1.5, 1.5);

            // Footer: application and page number, over a hairline.
            const double footer_top = page.height() - MARGIN - FOOTER + 8;
            p.setPen(QPen(style::palette::line, 0.6));
            p.drawLine(QPointF(MARGIN, footer_top), QPointF(page.width() - MARGIN, footer_top));
            p.setPen(style::palette::muted);
            p.setFont(font(8));
            const QRectF footer(MARGIN, footer_top + 4, width, 14);
            p.drawText(footer, Qt::AlignLeft | Qt::AlignVCenter, Tr::tr("Taller Matrix Harris"));
            p.drawText(footer, Qt::AlignRight | Qt::AlignVCenter,
                Tr::tr("Página %1 de %2").arg(number).arg(total));

            // The drawing, scaled down to fit (never up) and centred.
            const QRectF area(MARGIN, MARGIN + HEADER + 14, width,
                footer_top - (MARGIN + HEADER + 14) - 14);
            if (!content.scene || content.scene->items().isEmpty()) {
                p.setPen(style::palette::faint);
                p.setFont(font(11, false, true));
                p.drawText(area, Qt::AlignCenter, Tr::tr("Este esquema está vacío"));
                return;
            }
            const QRectF source = sourceRect(content.scene);
            const double scale = std::min({ area.width() / source.width(), area.height() / source.height(), 1.0 });
            QRectF target(0, 0, source.width() * scale, source.height() * scale);
            target.moveCenter(area.center());
            const TextsFromTheTop from_the_top(content.scene);
            content.scene->render(&p, target, source);
        }

    } // namespace

    bool writePdf(const QString& path, const QString& project_name, const std::vector<Page>& pages) {
        if (pages.empty()) return false;

        QPdfWriter pdf(path);
        pdf.setResolution(72); // painter units are points
        pdf.setTitle(project_name);
        pdf.setCreator(Tr::tr("Taller Matrix Harris"));
        pdf.setPageLayout(layoutFor(pages.front().scene));

        QPainter p;
        if (!p.begin(&pdf)) return false;
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);

        for (size_t i = 0; i < pages.size(); ++i) {
            if (i > 0) {
                // Each page takes the orientation its own drawing needs.
                pdf.setPageLayout(layoutFor(pages[i].scene));
                if (!pdf.newPage()) return false;
            }
            const QSizeF page = pdf.pageLayout().fullRect(QPageLayout::Point).size();
            paintPage(p, page, pages[i], project_name, static_cast<int>(i) + 1, static_cast<int>(pages.size()));
        }
        return p.end();
    }

    bool writeImage(const QString& path, QGraphicsScene* scene) {
        if (!scene || scene->items().isEmpty()) return false;
        const QRectF source = sourceRect(scene);
        // Twice the drawing's size, for sharp text, unless that is too big: at 2x a very
        // large diagram would take gigabytes and minutes with the window frozen. Then the
        // most that fits (the PDF keeps such a diagram as vectors).
        const double scale = std::min({ 2.0, MAX_IMAGE_SIDE / source.width(), MAX_IMAGE_SIDE / source.height(),
            std::sqrt(MAX_IMAGE_PIXELS / (source.width() * source.height())) });
        // Opaque white background: no alpha channel to store.
        QImage image((source.size() * scale).toSize(), QImage::Format_RGB32);
        if (image.isNull()) return false; // not enough memory
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);
        {
            const TextsFromTheTop from_the_top(scene);
            scene->render(&painter, QRectF(image.rect()), source);
        }
        painter.end();
        // "Quality" means JPEG quality; for PNG a high value would mean almost
        // no compression, so it keeps Qt's default there.
        const QString suffix = QFileInfo(path).suffix().toLower();
        const bool jpeg = suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg");
        return image.save(path, nullptr, jpeg ? 95 : -1);
    }

    QString safeFileName(const QString& name) {
        QString out = name;
        out.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|\x00-\x1F])")), QStringLiteral("-"));
        out = style::shownName(out.trimmed(), MAX_FILE_NAME);
        while (out.endsWith('.')) out.chop(1); // Windows drops trailing dots
        if (out.isEmpty()) return Tr::tr("Esquema");
        // Windows' device names, with or without an extension ("CON.png" is
        // the console on Windows 10), are no file: they get a mark.
        static const QRegularExpression device(QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])$)"),
            QRegularExpression::CaseInsensitiveOption);
        const QString stem = out.section('.', 0, 0).trimmed();
        if (device.match(stem).hasMatch()) out.insert(stem.size(), '_');
        return out;
    }

    QString numberedName(const QString& name, int n) {
        // One arg() for both: a second one would fill a "%1" in the name.
        return QStringLiteral("%1 (%2)").arg(name, QString::number(n));
    }

} // namespace ui::exporting
