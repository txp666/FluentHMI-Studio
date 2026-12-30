#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Widgets/Label.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QScopedValueRollback>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtWidgets/QLayout>
#include <QtWidgets/QPushButton>

#include <algorithm>
#include <utility>

namespace fhmi {

AppDialog::AppDialog(const QString &title, QWidget *parent) : FluentQt::MessageBoxBase(parent)
{
    setWindowTitle(title);
    auto *heading = new FluentQt::SubtitleLabel(title, widget());
    heading->setWordWrap(true);
    viewLayout()->addWidget(heading);

    yesButton()->setObjectName(QStringLiteral("appDialogAccept"));
    yesButton()->setText(QCoreApplication::translate("fhmi", "确定"));
    yesButton()->setDefault(true);

    // Keep MessageBoxBase's native cancelButton so FluentQtWidgets 0.3.3's #cancelButton
    // dialog stylesheet and DialogActionLayout uniform sizing stay active.
    cancelButton()->setText(QCoreApplication::translate("fhmi", "取消"));

    hBoxLayout()->setContentsMargins(24, 24, 24, 24);
    // A form's minimum-size hint must not force the overlay beyond its host window.
    hBoxLayout()->setSizeConstraint(QLayout::SetNoConstraint);
    widget()->installEventFilter(this);
}

void AppDialog::setPreferredSize(const QSize &size)
{
    m_preferredSize = size;
    updatePanelSize(true);
}

void AppDialog::setValidator(std::function<bool()> validator) { m_validator = std::move(validator); }

bool AppDialog::validate() const { return !m_validator || m_validator(); }

bool AppDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == widget() && event && event->type() == QEvent::LayoutRequest && !m_updatingPanelSize && isVisible()) {
        updatePanelSize(true);
    }
    return FluentQt::MessageBoxBase::eventFilter(watched, event);
}

void AppDialog::open()
{
    // QDialog::open() turns child dialogs into native sheets on macOS. Keep the Fluent
    // overlay in its host while retaining asynchronous accepted/rejected signals.
    setResult(QDialog::Rejected);
    show();
}

void AppDialog::showEvent(QShowEvent *event)
{
    if (!parentWidget()) {
        QScreen *screen = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
        const QSize available = screen ? screen->availableGeometry().size() : QSize(1280, 800);
        const QMargins m = hBoxLayout()->contentsMargins();
        const QSize marginSz(m.left() + m.right(), m.top() + m.bottom());
        const QSize panelAvail = (available - marginSz).expandedTo(QSize(1, 1));
        resize((effectivePanelSize(panelAvail) + marginSz).boundedTo(available));
    }
    FluentQt::MessageBoxBase::showEvent(event);
    updatePanelSize(true);
    // An embedded Fluent dialog takes keyboard focus in its host window.
    if (QGuiApplication::platformName() == u"offscreen")
        requestWindowActivation(window());
}

void AppDialog::resizeEvent(QResizeEvent *event)
{
    FluentQt::MessageBoxBase::resizeEvent(event);
    updatePanelSize(false);
}

QSize AppDialog::effectivePanelSize(const QSize &available) const
{
    const QSize avail = available.expandedTo(QSize(1, 1));
    QFrame *panel = widget();
    if (!panel)
        return m_preferredSize.boundedTo(avail);

    panel->ensurePolished();
    QSize target = m_preferredSize;
    if (QLayout *layout = panel->layout()) {
        layout->activate();
        const QSize minSz = layout->totalMinimumSize();
        target.setWidth(std::max(target.width(), minSz.width()));
        int targetW = std::min(target.width(), avail.width());
        int reqH = minSz.height();
        if (layout->hasHeightForWidth()) {
            const auto heightAtWidth = [&](int w) {
                const int hfw = layout->totalMinimumHeightForWidth(w);
                return hfw > 0 ? std::max(minSz.height(), hfw) : minSz.height();
            };
            reqH = heightAtWidth(targetW);
            if (reqH > avail.height() && targetW < avail.width()) {
                int bestW = avail.width();
                int bestH = heightAtWidth(avail.width());
                if (bestH <= avail.height()) {
                    int lo = targetW + 1;
                    int hi = avail.width();
                    while (lo <= hi) {
                        const int mid = lo + (hi - lo) / 2;
                        const int midH = heightAtWidth(mid);
                        if (midH <= avail.height()) {
                            bestW = mid;
                            bestH = midH;
                            hi = mid - 1;
                        } else {
                            lo = mid + 1;
                        }
                    }
                }
                targetW = bestW;
                reqH = bestH;
                target.setWidth(targetW);
            }
        }
        target.setHeight(std::max(target.height(), reqH));
    }
    return target.boundedTo(avail);
}

void AppDialog::updatePanelSize(bool allowTopLevelGrow)
{
    if (m_updatingPanelSize)
        return;
    const QScopedValueRollback<bool> guard(m_updatingPanelSize, true);

    QFrame *panel = widget();
    if (!panel)
        return;

    const QMargins margins = hBoxLayout()->contentsMargins();
    const QSize marginSz(margins.left() + margins.right(), margins.top() + margins.bottom());

    if (allowTopLevelGrow && !parentWidget() && isVisible()) {
        QScreen *screen = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
        const QSize screenAvail = screen ? screen->availableGeometry().size() : QSize(1280, 800);
        const QSize maxPanelAvail = (screenAvail - marginSz).expandedTo(QSize(1, 1));
        const QSize neededWindow = (effectivePanelSize(maxPanelAvail) + marginSz).boundedTo(screenAvail);
        if (width() < neededWindow.width() || height() < neededWindow.height())
            resize(size().expandedTo(neededWindow));
    }

    const QSize available = (size() - marginSz).expandedTo(QSize(1, 1));
    const QSize desired = effectivePanelSize(available);
    if (panel->size() != desired || panel->minimumSize() != desired || panel->maximumSize() != desired)
        panel->setFixedSize(desired);
}

} // namespace fhmi
