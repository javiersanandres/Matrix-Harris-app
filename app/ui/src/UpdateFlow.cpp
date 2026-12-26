#include "UpdateFlow.h"
#include "AppDialogs.h"
#include "BusySpinner.h"
#include "MainWindow.h"
#include "MinimizingProgressDialog.h"
#include "ProgressTrack.h"
#include "Translation.h"
#include "UiStyle.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QDesktopServices>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace ui {

    namespace {

        using Badge = StyledDialog::Badge;
        using Button = StyledDialog::ButtonStyle;

        constexpr int FREE_CHECK_MS = 400;

        // Notes longer than this are cut: laying out megabytes of HTML would
        // freeze the app.
        constexpr qsizetype MAX_NOTES = 20000;
        constexpr int NOTES_WIDTH = 420;
        constexpr int NOTES_MAX_HEIGHT = 240;

        // It is read from the network: never more than a short text.
        QString shownVersion(const QString& version) { return style::shownName(version, 20); }

        // "12,3 MB", as the installers' sizes are.
        QString megabytes(qulonglong bytes) {
            return Tr::tr("%1 MB").arg(QLocale().toString(static_cast<double>(bytes) / 1.0e6, 'f', 1));
        }

    } // namespace

    // ============================================================================
    // ReleaseNotes
    // ============================================================================

    ReleaseNotes::ReleaseNotes(const QString& html, QWidget* parent) : QTextBrowser(parent) {
        setObjectName("releaseNotes");
        setOpenLinks(false);
        connect(this, &QTextBrowser::anchorClicked, this, [](const QUrl& link) {
            if (mayOpen(link)) QDesktopServices::openUrl(link);
        });
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        setStyleSheet(QStringLiteral(R"(
QTextBrowser#releaseNotes {
    background: #F5F6FA; border: 1px solid #E3E6EF; border-radius: 10px;
    color: #4B5068; font-size: 10pt; padding: 4px 6px;
}
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #D6DAE4; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: #B8BDCB; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)"));
        document()->setIndentWidth(20); // lists: close to the edge
        setHtml(simplified(html.left(MAX_NOTES)));

        // As tall as the notes, up to a limit; past it they scroll.
        setFixedWidth(NOTES_WIDTH);
        ensurePolished();
        document()->setTextWidth(NOTES_WIDTH - 14 - 12);
        const int height = static_cast<int>(std::ceil(document()->size().height())) + 10;
        setFixedHeight(std::clamp(height, 44, NOTES_MAX_HEIGHT));
    }

    bool ReleaseNotes::mayOpen(const QUrl& link) {
        return link.isValid() && link.scheme() == QLatin1String("https") && !link.host().isEmpty();
    }

    QString ReleaseNotes::simplified(const QString& html) {
        static const QSet<QString> allowed{ "p", "div", "ul", "ol", "li", "h1", "h2", "h3", "h4", "b", "strong",
            "i", "em", "u", "code", "a" };
        static const QSet<QString> with_contents_out{ "style", "script", "head", "title" };
        constexpr int DEEPEST = 12;

        QString out;
        QStringList open; // the tags to close
        const auto closeDownTo = [&](qsizetype depth) {
            while (open.size() > depth) out += QStringLiteral("</%1>").arg(open.takeLast());
        };
        qsizetype at = 0;
        while (at < html.size()) {
            const qsizetype lt = html.indexOf(QLatin1Char('<'), at);
            out += QStringView(html).mid(at, lt < 0 ? -1 : lt - at);
            if (lt < 0) break;
            if (QStringView(html).mid(lt).startsWith(QLatin1String("<!--"))) {
                const qsizetype end = html.indexOf(QLatin1String("-->"), lt + 4);
                at = end < 0 ? html.size() : end + 3;
                continue;
            }
            qsizetype i = lt + 1;
            const bool closing = i < html.size() && html.at(i) == QLatin1Char('/');
            if (closing) ++i;
            const qsizetype name_from = i;
            while (i < html.size() && html.at(i).isLetterOrNumber()) ++i;
            const QString name = html.mid(name_from, i - name_from).toLower();
            if (name.isEmpty() && !(i < html.size() && html.at(i) == QLatin1Char('!'))) {
                out += QStringLiteral("&lt;"); // no tag: "a < b"
                at = lt + 1;
                continue;
            }
            // Up to its ">", which may also be inside a quoted value.
            const qsizetype values_from = i;
            QChar quote;
            while (i < html.size() && (!quote.isNull() || html.at(i) != QLatin1Char('>'))) {
                const QChar c = html.at(i++);
                if (!quote.isNull()) { if (c == quote) quote = QChar(); }
                else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) quote = c;
            }
            const QString values = html.mid(values_from, i - values_from);
            at = std::min(i + 1, html.size());

            if (with_contents_out.contains(name)) {
                if (closing) continue;
                const qsizetype end = html.indexOf(QStringLiteral("</") + name, at, Qt::CaseInsensitive);
                at = end < 0 ? html.size() : end;
                continue;
            }
            if (name == QLatin1String("br")) { out += QStringLiteral("<br>"); continue; }
            if (!allowed.contains(name)) {
                if (!out.isEmpty() && !out.back().isSpace()) out += QLatin1Char(' '); // cells, for one, do not run together
                continue;
            }
            if (closing) {
                const qsizetype last = open.lastIndexOf(name);
                if (last >= 0) closeDownTo(last);
                continue;
            }
            // A paragraph or an entry left open ends where the next one starts.
            if (!open.isEmpty() && open.last() == name && (name == QLatin1String("li") || name == QLatin1String("p")))
                closeDownTo(open.size() - 1);
            if (open.size() >= DEEPEST) continue;
            QString link;
            if (name == QLatin1String("a")) {
                static const QRegularExpression href(QStringLiteral("href\\s*=\\s*(\"([^\"]*)\"|'([^']*)')"),
                    QRegularExpression::CaseInsensitiveOption);
                const auto match = href.match(values);
                link = (match.captured(2) + match.captured(3)).replace(QLatin1String("&amp;"), QLatin1String("&"));
                if (!mayOpen(QUrl(link))) continue; // its text stays
                link = QStringLiteral(" href=\"%1\"").arg(QUrl(link).toString(QUrl::FullyEncoded).toHtmlEscaped());
            }
            out += QLatin1Char('<') + name + link + QLatin1Char('>');
            open.push_back(name);
        }
        closeDownTo(0);
        return out;
    }

    QVariant ReleaseNotes::loadResource(int type, const QUrl&) {
        // Not an empty answer: Qt then tries the address by itself.
        if (type == QTextDocument::ImageResource) {
            QImage nothing(1, 1, QImage::Format_ARGB32_Premultiplied);
            nothing.fill(Qt::transparent);
            return nothing;
        }
        return QByteArray("");
    }

    // ============================================================================
    // UpdateFlow
    // ============================================================================

    UpdateFlow::UpdateFlow(Engine engine, QObject* parent)
        : QObject(parent), engine_(std::move(engine))
    {
        pending_timer_ = new QTimer(this);
        pending_timer_->setInterval(FREE_CHECK_MS);
        connect(pending_timer_, &QTimer::timeout, this, &UpdateFlow::presentPending);

        frame_timer_ = new QTimer(this);
        frame_timer_->setInterval(16);
        connect(frame_timer_, &QTimer::timeout, this, &UpdateFlow::refreshDownload);
    }

    UpdateFlow::~UpdateFlow() {
        delete dialog_.data();
    }

    void UpdateFlow::setWindow(MainWindow* window) {
        window_ = window;
    }

    // ── Showing ───────────────────────────────────────────────────────────────

    bool UpdateFlow::windowIsFree() const {
        if (!offers_allowed_ || !window_ || !window_->isVisible() || window_->isMinimized()) return false;
        if (window_->touring() || window_->midOperation() || MinimizingProgressDialog::working()) return false;
        if (QApplication::activeModalWidget() || QApplication::activePopupWidget()) return false;
        if (QApplication::mouseButtons() != Qt::NoButton) return false; // something is being dragged
        const QWidget* focus = QApplication::focusWidget();
        return !(qobject_cast<const QLineEdit*>(focus) || qobject_cast<const QTextEdit*>(focus)
            || qobject_cast<const QPlainTextEdit*>(focus) || qobject_cast<const QAbstractSpinBox*>(focus));
    }

    void UpdateFlow::present(Show show, bool asked) {
        pending_ = nullptr;
        pending_timer_->stop();
        // The user is looking at this update's window: the next one takes its place.
        if (asked || dialog_) {
            asked_ = asked;
            (this->*show)();
            return;
        }
        pending_ = show;
        pending_timer_->start();
    }

    void UpdateFlow::presentPending() {
        if (!pending_ || !windowIsFree()) return;
        const Show show = pending_;
        pending_ = nullptr;
        pending_timer_->stop();
        asked_ = false;
        (this->*show)();
    }

    void UpdateFlow::open(StyledDialog* dialog, std::function<void(int choice)> answer) {
        closeDialog();
        dialog_ = dialog;
        connect(dialog, &QDialog::finished, this, [this, dialog, answer = std::move(answer)] {
            const int choice = dialog->choice();
            if (dialog_ == dialog) closeDialog();
            // Once the click that closed it has been dealt with: the answer may
            // open another dialog, or close the app.
            QMetaObject::invokeMethod(this, [answer, choice] { answer(choice); }, Qt::QueuedConnection);
        });
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    }

    void UpdateFlow::closeDialog() {
        frame_timer_->stop();
        if (!dialog_) return;
        StyledDialog* old = dialog_;
        dialog_ = nullptr;
        disconnect(old, nullptr, this, nullptr);
        old->hide();
        old->deleteLater();
    }

    // ── What the user asks for ────────────────────────────────────────────────

    void UpdateFlow::checkNow() {
        if (dialog_) {
            dialog_->raise();
            dialog_->activateWindow();
            return;
        }
        switch (stage_) {
        case Stage::Idle:
        case Stage::Checking: // its window was closed by a change of window
            stage_ = Stage::Checking;
            present(&UpdateFlow::showChecking, true);
            engine_.check();
            break;
        case Stage::Offered:     present(&UpdateFlow::showOffer, true); break;
        case Stage::Downloading: present(&UpdateFlow::showDownload, true); break;
        case Stage::Ready:       present(&UpdateFlow::showReady, true); break;
        }
    }

    void UpdateFlow::startDownload() {
        if (!engine_.download(offer_.version)) {
            // Another check has found something else meanwhile: that is offered.
            stage_ = Stage::Idle;
            checkNow();
            return;
        }
        stage_ = Stage::Downloading;
        done_ = total_ = 0;
        download_clock_.start();
        present(&UpdateFlow::showDownload, true);
    }

    void UpdateFlow::install() {
        if (!window_) return;
        // Asks about unsaved changes. If the user goes back, the installer stays
        // ready: Ayuda › Buscar actualizaciones… offers it again.
        const QPointer<UpdateFlow> self(this);
        const bool may_close = window_->prepareToCloseForUpdate();
        if (!self || !may_close) return;

        QApplication::setOverrideCursor(Qt::WaitCursor); // the whole installer is checked again
        const bool started = engine_.install();
        QApplication::restoreOverrideCursor();
        if (started) {
            engine_.quit();
            return;
        }
        if (window_) window_->updateDidNotStart();
        stage_ = Stage::Idle;
        engine_.cancel();
        present(&UpdateFlow::showInstallError, true);
    }

    // ── What the engine answers ───────────────────────────────────────────────

    void UpdateFlow::upToDate() {
        if (cancelled_checks_ > 0) { --cancelled_checks_; return; }
        if (stage_ != Stage::Checking) return; // the daily check: nothing to say
        stage_ = Stage::Idle;
        present(&UpdateFlow::showUpToDate, true);
    }

    void UpdateFlow::found(const Offer& offer) {
        if (cancelled_checks_ > 0) { --cancelled_checks_; return; }
        // One is being downloaded or ready to install, or the user is reading
        // about it: the next check will bring this one.
        if (stage_ == Stage::Downloading || stage_ == Stage::Ready || (stage_ == Stage::Offered && dialog_)) return;
        const bool asked = stage_ == Stage::Checking;
        offer_ = offer;
        stage_ = Stage::Offered;
        present(&UpdateFlow::showOffer, asked);
    }

    void UpdateFlow::failed(bool in_download, bool bad_signature) {
        if (in_download) {
            if (stage_ != Stage::Downloading) return;
            stage_ = Stage::Idle;
            present(bad_signature ? &UpdateFlow::showSignatureError : &UpdateFlow::showDownloadError, false);
            return;
        }
        if (cancelled_checks_ > 0) { --cancelled_checks_; return; }
        if (stage_ != Stage::Checking) return; // the daily check, perhaps with no connection
        stage_ = Stage::Idle;
        present(&UpdateFlow::showCheckError, true);
    }

    void UpdateFlow::progress(qulonglong done, qulonglong total) {
        if (stage_ != Stage::Downloading) return;
        done_ = done;
        total_ = total;
    }

    void UpdateFlow::downloaded() {
        if (stage_ != Stage::Downloading) return;
        stage_ = Stage::Ready;
        present(&UpdateFlow::showReady, false);
    }

    // ── The dialogs ───────────────────────────────────────────────────────────

    void UpdateFlow::showChecking() {
        auto* dlg = new StyledDialog(Badge::Info, Tr::tr("Buscando actualizaciones"), window_);
        dlg->setEmblem(new BusySpinner);
        dlg->setMessage(Tr::tr("Comprobando si hay una versión nueva…"));
        dlg->addButton(Tr::tr("Cancelar"), 0, Button::Secondary, false, true);
        open(dlg, [this](int) {
            // Its answer may be on its way already.
            if (stage_ != Stage::Checking) return;
            stage_ = Stage::Idle;
            ++cancelled_checks_;
        });
    }

    void UpdateFlow::showUpToDate() {
        auto* dlg = new StyledDialog(Badge::Success, Tr::tr("Tienes la última versión"), window_);
        dlg->setMessage(Tr::tr("Taller Matrix Harris %1 es la versión más reciente.")
            .arg(QCoreApplication::applicationVersion()));
        dlg->addButton(Tr::tr("Cerrar"), 0, Button::Primary, true, true);
        open(dlg, [](int) {});
    }

    void UpdateFlow::showOffer() {
        enum { Later, Skip, Accept };
        const bool on_the_web = !offer_.web_page.isEmpty();
        auto* dlg = new StyledDialog(Badge::App, Tr::tr("Hay una versión nueva"), window_);
        QString message = Tr::tr("Taller Matrix Harris %1 ya está disponible. Ahora tienes la versión %2.")
            .arg(shownVersion(offer_.version), QCoreApplication::applicationVersion());
        if (offer_.critical)
            message += QStringLiteral("\n\n") + Tr::tr("Es una actualización importante: te recomendamos instalarla.");
        dlg->setMessage(message);
        if (!offer_.notes.trimmed().isEmpty()) {
            auto* body = new QWidget;
            auto* column = new QVBoxLayout(body);
            column->setContentsMargins(0, 4, 0, 0);
            column->setSpacing(6);
            auto* heading = new QLabel(Tr::tr("Novedades"), body);
            heading->setStyleSheet(QStringLiteral("color: #8A90A2; font-size: 9pt; font-weight: 700;"));
            column->addWidget(heading);
            column->addWidget(new ReleaseNotes(offer_.notes, body));
            dlg->setBody(body);
        }
        // One that shows on its own may meet an Enter meant for something else.
        if (!offer_.critical) dlg->addButton(Tr::tr("Omitir esta versión"), Skip, Button::Secondary);
        dlg->addButton(Tr::tr("Más tarde"), Later, Button::Secondary, !asked_, true);
        dlg->addButton(on_the_web ? Tr::tr("Abrir la página") : Tr::tr("Actualizar"), Accept, Button::Primary, asked_);
        open(dlg, [this, on_the_web](int choice) {
            if (stage_ != Stage::Offered) return;
            if (choice == Accept && !on_the_web) {
                startDownload();
                return;
            }
            stage_ = Stage::Idle;
            if (choice == Accept) {
                const QUrl page(offer_.web_page);
                if (ReleaseNotes::mayOpen(page)) QDesktopServices::openUrl(page);
            }
            else if (choice == Skip) engine_.skip(offer_.version);
        });
    }

    void UpdateFlow::showDownload() {
        enum { Hide, Cancel };
        auto* dlg = new StyledDialog(Badge::Info,
            Tr::tr("Descargando la versión %1").arg(shownVersion(offer_.version)), window_);
        dlg->setEmblem(new BusySpinner);
        dlg->setMessage(Tr::tr("Puedes seguir trabajando mientras tanto: te avisaremos cuando esté lista para instalarse."));
        auto* body = new QWidget;
        auto* column = new QVBoxLayout(body);
        column->setContentsMargins(0, 4, 0, 0);
        column->setSpacing(8);
        track_ = new ProgressTrack(body);
        column->addWidget(track_);
        caption_ = new QLabel(body);
        caption_->setStyleSheet(QStringLiteral("color: #8A90A2; font-size: 9pt;"));
        // Its text changes while the dialog is on screen: it must not resize it.
        caption_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        column->addWidget(caption_);
        dlg->setBody(body);
        dlg->addButton(Tr::tr("Cancelar"), Cancel, Button::Secondary);
        dlg->addButton(Tr::tr("Seguir trabajando"), Hide, Button::Primary, true, true);
        refreshDownload();
        open(dlg, [this](int choice) {
            // Finished meanwhile: what came then is waiting to be shown.
            if (choice != Cancel || (stage_ != Stage::Downloading && stage_ != Stage::Ready)) return;
            stage_ = Stage::Idle;
            pending_ = nullptr;
            pending_timer_->stop();
            engine_.cancel();
        });
        frame_timer_->start();
    }

    void UpdateFlow::refreshDownload() {
        if (!track_ || !caption_) return;
        const double t = download_clock_.elapsed() / 1000.0;
        if (total_ > 0 && done_ >= total_) {
            track_->setIndeterminate(t);
            caption_->setText(Tr::tr("Comprobando el instalador…"));
        }
        else if (total_ > 0) {
            track_->setFraction(static_cast<double>(done_) / static_cast<double>(total_));
            caption_->setText(Tr::tr("%1 de %2").arg(megabytes(done_), megabytes(total_)));
        }
        else {
            track_->setIndeterminate(t);
            caption_->setText(done_ > 0 ? megabytes(done_) : Tr::tr("Conectando…"));
        }
    }

    void UpdateFlow::showReady() {
        enum { Later, Install };
        auto* dlg = new StyledDialog(Badge::Success,
            Tr::tr("La versión %1 está lista para instalarse").arg(shownVersion(offer_.version)), window_);
        dlg->setMessage(Tr::tr("La aplicación se cerrará, se actualizará y se volverá a abrir. Si tienes cambios sin "
                               "guardar, antes te preguntará qué hacer con ellos.\n\n"
                               "También puedes instalarla más tarde desde Ayuda › Buscar actualizaciones…"));
        dlg->addButton(Tr::tr("Más tarde"), Later, Button::Secondary, !asked_, true);
        dlg->addButton(Tr::tr("Instalar ahora"), Install, Button::Primary, asked_);
        open(dlg, [this](int choice) {
            if (stage_ == Stage::Ready && choice == Install) install();
        });
    }

    void UpdateFlow::showCheckError() {
        auto* dlg = new StyledDialog(Badge::Error, Tr::tr("No se han podido buscar actualizaciones"), window_);
        dlg->setMessage(Tr::tr("Comprueba la conexión a Internet e inténtalo de nuevo más tarde."));
        dlg->addButton(Tr::tr("Entendido"), 0, Button::Primary, true, true);
        open(dlg, [](int) {});
    }

    void UpdateFlow::showDownloadError() {
        enum { Close, Retry };
        auto* dlg = new StyledDialog(Badge::Error, Tr::tr("No se ha podido descargar la versión nueva"), window_);
        dlg->setMessage(Tr::tr("Comprueba la conexión a Internet y que quede espacio en el disco. No se ha cambiado "
                               "nada en la aplicación."));
        dlg->addButton(Tr::tr("Cerrar"), Close, Button::Secondary, false, true);
        dlg->addButton(Tr::tr("Reintentar"), Retry, Button::Primary, true);
        open(dlg, [this](int choice) {
            if (choice == Retry && stage_ == Stage::Idle) startDownload();
        });
    }

    void UpdateFlow::showSignatureError() {
        auto* dlg = new StyledDialog(Badge::Error, Tr::tr("El instalador descargado no es de fiar"), window_);
        dlg->setMessage(Tr::tr("No lleva la firma del autor de la aplicación: puede haberse dañado al descargarse o "
                               "haber sido modificado. Se ha borrado sin abrirlo y no se ha cambiado nada en la "
                               "aplicación."));
        dlg->addButton(Tr::tr("Entendido"), 0, Button::Primary, true, true);
        open(dlg, [](int) {});
    }

    void UpdateFlow::showInstallError() {
        auto* dlg = new StyledDialog(Badge::Error, Tr::tr("No se ha podido iniciar la instalación"), window_);
        dlg->setMessage(Tr::tr("No se ha cambiado nada en la aplicación y puedes seguir trabajando. Para intentarlo de "
                               "nuevo, elige Ayuda › Buscar actualizaciones…"));
        dlg->addButton(Tr::tr("Entendido"), 0, Button::Primary, true, true);
        open(dlg, [](int) {});
    }

} // namespace ui
