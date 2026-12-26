#include "PieceClipboard.h"
#include "Translation.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>

using namespace hypergraph_logic;

namespace ui::clipboard {

    namespace {

        // The clipboard's copy, if it is one this version can read.
        std::optional<json> readPayload() {
            const QMimeData* data = QGuiApplication::clipboard()->mimeData();
            if (!data || !data->hasFormat(QString::fromLatin1(MIME_TYPE))) return std::nullopt;
            const QByteArray bytes = data->data(QString::fromLatin1(MIME_TYPE));
            json payload = json::parse(bytes.constData(), bytes.constData() + bytes.size(), nullptr, false);
            if (payload.is_discarded() || !payload.is_object()) return std::nullopt;
            // Any program can fill the clipboard: each field's type is checked before it
            // is read (json::value throws on another type, and this runs in Qt slots).
            const auto format = payload.find("format");
            if (format == payload.end() || !format->is_string() || format->get<std::string>() != FORMAT) return std::nullopt;
            const auto version = payload.find("version");
            if (version == payload.end() || !version->is_number_integer() || *version != VERSION) return std::nullopt;
            const auto graph = payload.find("graph");
            if (graph == payload.end() || !graph->is_object()) return std::nullopt;
            return payload;
        }

        std::optional<GraphicalHypergraph> readGraph(const json& payload) {
            try {
                GraphicalHypergraph g = GraphicalHypergraph::fromJSON(payload["graph"]);
                if (g.getAllNodes().empty()) return std::nullopt;
                return g;
            }
            catch (const std::exception&) {
                return std::nullopt;
            }
        }

    } // namespace

    void copy(const GraphicalHypergraph& piece, const QString& description) {
        int boxes = 0;
        for (const auto& n : piece.getAllNodes()) boxes += !n->isDummy();

        json payload;
        payload["format"] = FORMAT;
        payload["version"] = VERSION;
        payload["description"] = description.toStdString();
        payload["boxes"] = boxes;
        piece.toJSON(payload["graph"]);

        const std::string text = payload.dump();
        auto* data = new QMimeData;
        data->setData(QString::fromLatin1(MIME_TYPE), QByteArray(text.data(), static_cast<qsizetype>(text.size())));
        QGuiApplication::clipboard()->setMimeData(data); // the clipboard owns it
    }

    std::optional<GraphicalHypergraph> piece() {
        const auto payload = readPayload();
        if (!payload) return std::nullopt;
        return readGraph(*payload);
    }

    QString description() {
        const auto payload = readPayload();
        if (!payload) return QString();
        const auto graph = readGraph(*payload);
        if (!graph) return QString();
        const auto text = payload->find("description");
        const QString what = text != payload->end() && text->is_string()
            ? QString::fromStdString(text->get<std::string>()) : QString();
        // Counted in the piece itself rather than taken from the clipboard's word.
        int boxes = 0;
        for (const auto& n : graph->getAllNodes()) boxes += !n->isDummy();
        const QString count = boxes == 1 ? Tr::tr("1 caja") : Tr::tr("%1 cajas").arg(boxes);
        return what.isEmpty() ? count : QStringLiteral("%1 (%2)").arg(what, count);
    }

    bool hasPiece() {
        return piece().has_value();
    }

} // namespace ui::clipboard
