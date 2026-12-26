#include "runtime/ui_helpers.h"

#include "core/i18n.h"
#include "core/protocol_parser.h"

#include <FluentQtWidgets/Dialogs/ColorDialog.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>

#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Widgets/SmoothScrollDelegate.h>
#include <FluentQtWidgets/Widgets/ToolTip.h>

#include <QtCore/QBitArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QLibraryInfo>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QTimer>
#include <QtCore/QVersionNumber>
#include <QtGui/QFontMetricsF>
#include <QtGui/QImageReader>
#include <QtGui/QIntValidator>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QTextLayout>
#include <QtGui/QTextOption>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAbstractScrollArea>
#include <QtWidgets/QAbstractSpinBox>
#include <QtWidgets/QApplication>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOptionFrame>
#include <QtWidgets/QTableView>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fhmi {

namespace {

class SquareFollower : public QObject
{
  public:
    SquareFollower(QAbstractButton *button, QWidget *field) : QObject(button), m_button(button), m_field(field)
    {
        field->installEventFilter(this);
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if ((event->type() == QEvent::Resize || event->type() == QEvent::Show) && m_button && m_field) {
            const int side = m_field->height();
            if (side > 0 && m_button->size() != QSize(side, side)) {
                m_button->setFixedSize(side, side);
            }
        }
        return false;
    }

  private:
    QPointer<QAbstractButton> m_button;
    QPointer<QWidget> m_field;
};

class HorizontalWheelFilter : public QObject
{
  public:
    explicit HorizontalWheelFilter(QAbstractScrollArea *area) : QObject(area), m_area(area)
    {
        if (area && area->viewport()) {
            area->viewport()->installEventFilter(this);
        }
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (!m_area || watched != m_area->viewport() || event->type() != QEvent::Wheel) {
            return false;
        }
        auto *wheel = static_cast<QWheelEvent *>(event);
        if (!(wheel->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) {
            return false;
        }
        QScrollBar *hbar = m_area->horizontalScrollBar();
        if (!hbar || hbar->maximum() <= hbar->minimum()) {
            wheel->accept();
            return true;
        }
        const QPoint pixel = wheel->pixelDelta();
        const QPoint angle = wheel->angleDelta();
        int step = 0;
        if (!pixel.isNull()) {
            step = pixel.y() != 0 ? pixel.y() : pixel.x();
        } else {
            const int delta = angle.y() != 0 ? angle.y() : angle.x();
            if (delta != 0) {
                const int unit = std::max(60, hbar->singleStep() * 3);
                step = int(std::lround(double(delta) / 120.0 * double(unit)));
                if (step == 0) {
                    step = delta > 0 ? 1 : -1;
                }
            }
        }
        if (step != 0) {
            hbar->setValue(std::clamp(hbar->value() - step, hbar->minimum(), hbar->maximum()));
        }
        wheel->accept();
        return true;
    }

  private:
    QPointer<QAbstractScrollArea> m_area;
};

class TableWheelFilter : public QObject
{
  public:
    explicit TableWheelFilter(QTableView *table) : QObject(table), m_table(table)
    {
        table->viewport()->installEventFilter(this);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() != QEvent::Wheel || !m_table || watched != m_table->viewport())
            return false;
        auto *wheel = static_cast<QWheelEvent *>(event);
        if (wheel->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))
            return false;

        const int pixels = wheel->pixelDelta().y();
        const int angle = wheel->angleDelta().y();
        const int rawDelta = pixels != 0 ? pixels : angle;
        QScrollBar *vbar = m_table->verticalScrollBar();
        if (rawDelta == 0 || !vbar || vbar->maximum() <= vbar->minimum())
            return false;
        if ((rawDelta < 0 && vbar->value() >= vbar->maximum()) ||
            (rawDelta > 0 && vbar->value() <= vbar->minimum())) {
            m_remainder = 0.0;
            return false;
        }

        int step = pixels;
        if (pixels != 0) {
            m_remainder = 0.0;
        } else {
            const auto *header = m_table->verticalHeader();
            const int baseRow = std::max(28, header ? header->defaultSectionSize() : 36);
            const int page = std::max(baseRow, m_table->viewport()->height());
            const int notchStep = std::min(baseRow * 3, std::max(baseRow, page / 3));
            if (!m_clock.isValid() || m_clock.elapsed() > 300 || m_remainder * angle < 0)
                m_remainder = 0.0;
            m_clock.start();
            m_remainder += (double(angle) / 120.0) * double(notchStep);
            step = int(m_remainder);
            m_remainder -= step;
        }
        if (step != 0) {
            vbar->setValue(std::clamp(vbar->value() - step, vbar->minimum(), vbar->maximum()));
            if (auto *smooth = m_table->findChild<FluentQt::SmoothScrollDelegate *>(Qt::FindDirectChildrenOnly);
                smooth && smooth->verticalScrollBar())
                smooth->verticalScrollBar()->resetValue(vbar->value());
        }
        wheel->accept();
        return true;
    }

  private:
    QPointer<QTableView> m_table;
    QElapsedTimer m_clock;
    double m_remainder = 0.0;
};

class Qt6120SpinBoxFieldFilter final : public QObject
{
  public:
    explicit Qt6120SpinBoxFieldFilter(QObject *parent) : QObject(parent) {}

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (m_applying)
            return false;
        const auto type = event->type();
        if (type != QEvent::Resize && type != QEvent::Move && type != QEvent::Show && type != QEvent::Polish &&
            type != QEvent::StyleChange) {
            return false;
        }
        QAbstractSpinBox *spin = nullptr;
        QLineEdit *edit = nullptr;
        if (auto *lineEdit = qobject_cast<QLineEdit *>(watched)) {
            if (type != QEvent::Move && type != QEvent::Resize)
                return false;
            spin = qobject_cast<QAbstractSpinBox *>(lineEdit->parentWidget());
            edit = lineEdit;
        } else if (auto *spinBox = qobject_cast<QAbstractSpinBox *>(watched)) {
            if (type == QEvent::Move)
                return false;
            spin = spinBox;
        }
        if (!spin || spin->buttonSymbols() != QAbstractSpinBox::NoButtons)
            return false;
        if (!edit)
            edit = spin->findChild<QLineEdit *>(QString(), Qt::FindDirectChildrenOnly);
        if (!edit)
            return false;
        QStyleOptionFrame option;
        option.initFrom(spin);
        const QRect contents = spin->style()->subElementRect(QStyle::SE_LineEditContents, &option, spin);
        const QRect field = QStyle::visualRect(option.direction, option.rect, contents);
        if (field.isValid() && edit->geometry() != field) {
            const QScopedValueRollback<bool> guard(m_applying, true);
            edit->setGeometry(field);
        }
        return false;
    }

  private:
    bool m_applying = false;
};

} // namespace

void installSpinBoxGeometryFix()
{
    if (!qApp || QLibraryInfo::version() != QVersionNumber(6, 12, 0))
        return;
    if (qApp->property("_fhmiQt6120SpinBoxFix").toBool())
        return;
    qApp->setProperty("_fhmiQt6120SpinBoxFix", true);
    qApp->installEventFilter(new Qt6120SpinBoxFieldFilter(qApp));
}

Q_COREAPP_STARTUP_FUNCTION(installSpinBoxGeometryFix)

void keepSquareBeside(QAbstractButton *button, QWidget *field)
{
    const QString compact =
        QStringLiteral("QToolButton[fqw=\"ToolButton\"] { padding: 0px; min-width: 0px; min-height: 0px; }");
    FluentQt::FluentStyleSheet::setCustomStyleSheet(button, compact, compact);
    new SquareFollower(button, field);
}

void initExtraDialogButton(QAbstractButton *button)
{
    if (!button)
        return;
    button->setAttribute(Qt::WA_LayoutUsesWidgetRect, true);
    button->setAttribute(Qt::WA_MacShowFocusRect, false);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(32);
    const QString qss = QStringLiteral("QPushButton[fqw=\"PushButton\"] { padding: 0px 12px; }");
    FluentQt::FluentStyleSheet::setCustomStyleSheet(button, qss, qss);
}

void fluentToolTip(QWidget *widget, const QString &text)
{
    if (!text.isEmpty()) {
        widget->setToolTip(text);
    }
    if (!widget->findChild<FluentQt::ToolTipFilter *>(Qt::FindDirectChildrenOnly))
        widget->installEventFilter(new FluentQt::ToolTipFilter(widget));
}

QWidget *visibleWindow(QWidget *widget)
{
    if (!widget) {
        return nullptr;
    }
    QWidget *host = widget->window();
    if (!host) {
        return widget;
    }
    // The standalone player embeds the runtime canvas inside a QGraphicsProxyWidget.
    if (const auto *proxy = host->graphicsProxyWidget(); proxy && proxy->scene()) {
        const auto views = proxy->scene()->views();
        if (!views.isEmpty()) {
            return views.first()->window();
        }
    }
    return host;
}

void requestWindowActivation(QWidget *window)
{
    window->activateWindow();
    // The offscreen plugin can leave keyboard focus on the previous top-level widget.
    if (QGuiApplication::platformName() == u"offscreen") {
        QT_IGNORE_DEPRECATIONS(QApplication::setActiveWindow(window);)
    }
}

void enableHorizontalWheelScroll(QAbstractScrollArea *area)
{
    if (area && area->viewport()) {
        new HorizontalWheelFilter(area);
    }
}

namespace {

int wrappedTextHeight(const QString &text, const QFont &font, int width, Qt::Alignment alignment)
{
    if (text.isEmpty() || width <= 1)
        return 0;
    QTextOption textOpt(alignment);
    textOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    qreal total = 0.0;
    const QFontMetricsF fm(font);
    const auto paragraphs = text.split(QLatin1Char('\n'));
    for (const QString &para : paragraphs) {
        if (para.isEmpty()) {
            total += fm.lineSpacing();
            continue;
        }
        QTextLayout layout(para, font);
        layout.setTextOption(textOpt);
        layout.beginLayout();
        while (true) {
            QTextLine line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(width);
            line.setPosition(QPointF(0.0, total));
            total += line.height();
        }
        layout.endLayout();
    }
    return int(std::ceil(total));
}

QRect itemTextRect(const QStyleOptionViewItem &itemOption)
{
    const QStyle *style = itemOption.widget ? itemOption.widget->style() : QApplication::style();
    QRect rect = style->subElementRect(QStyle::SE_ItemViewItemText, &itemOption, itemOption.widget);
    // Ensure comfortable horizontal breathing room even when style returns raw cell bounds.
    const int minLeft = itemOption.rect.left() +
                        ((itemOption.features & QStyleOptionViewItem::HasDecoration) ? 32 : 12);
    if (rect.left() < minLeft)
        rect.setLeft(minLeft);
    if (rect.right() > itemOption.rect.right() - 10)
        rect.setRight(itemOption.rect.right() - 10);
    return rect;
}

class WrappingTableDelegate : public FluentQt::TableItemDelegate
{
  public:
    explicit WrappingTableDelegate(QTableView *view) : FluentQt::TableItemDelegate(view)
    {
        connect(view, &QTableView::entered, this, [this, view](const QModelIndex &index) {
            setHoverRow(index.row());
            if (view->viewport())
                view->viewport()->update();
        });
        connect(view, &QTableView::pressed, this, [this, view](const QModelIndex &index) {
            if (view->selectionMode() != QAbstractItemView::NoSelection) {
                setPressedRow(index.row());
                if (view->viewport())
                    view->viewport()->update();
            }
        });
        class PointerStateWatcher : public QObject
        {
          public:
            PointerStateWatcher(QTableView *v, WrappingTableDelegate *d) : QObject(v), m_delegate(d)
            {
                v->installEventFilter(this);
                if (v->viewport())
                    v->viewport()->installEventFilter(this);
            }
            bool eventFilter(QObject *, QEvent *event) override
            {
                if (event->type() == QEvent::Leave)
                    m_delegate->setHoverRow(-1);
                else if (event->type() == QEvent::MouseButtonRelease)
                    m_delegate->setPressedRow(-1);
                return false;
            }
          private:
            WrappingTableDelegate *m_delegate;
        };
        new PointerStateWatcher(view, this);
    }

    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        FluentQt::TableItemDelegate::initStyleOption(option, index);
        if (m_suppressBaseText)
            option->text.clear();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize base = FluentQt::TableItemDelegate::sizeHint(option, index);
        if (option.rect.width() <= 0)
            return base;
        QStyleOptionViewItem itemOption(option);
        initStyleOption(&itemOption, index);
        if (itemOption.text.isEmpty())
            return base;
        const QRect textRect = itemTextRect(itemOption);
        const int h = wrappedTextHeight(itemOption.text, itemOption.font, std::max(16, textRect.width()),
                                        itemOption.displayAlignment) + 14;
        base.setHeight(std::max(base.height(), h));
        return base;
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem itemOption(option);
        itemOption.rect.adjust(0, 2, 0, -2);
        initStyleOption(&itemOption, index);
        if (itemOption.text.isEmpty()) {
            FluentQt::TableItemDelegate::paint(painter, option, index);
            return;
        }
        {
            const QScopedValueRollback<bool> suppress(m_suppressBaseText, true);
            FluentQt::TableItemDelegate::paint(painter, option, index);
        }
        const QRect textRect = itemTextRect(itemOption);
        if (textRect.width() <= 4 || textRect.height() <= 4)
            return;
        const Qt::Alignment hAlign = itemOption.displayAlignment & Qt::AlignHorizontal_Mask;
        QTextOption textOpt(hAlign ? hAlign : Qt::Alignment(Qt::AlignLeft));
        textOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        const int neededH = wrappedTextHeight(itemOption.text, itemOption.font, textRect.width(), hAlign);
        QRectF drawRect(textRect);
        if (neededH < textRect.height()) {
            const qreal dy = (textRect.height() - neededH) / 2.0;
            drawRect.adjust(0.0, dy, 0.0, -dy);
        } else {
            drawRect.adjust(0.0, 2.0, 0.0, -2.0);
        }
        painter->save();
        painter->setClipRect(option.rect);
        painter->setFont(itemOption.font);
        painter->setPen(itemOption.palette.color(QPalette::Text));
        painter->drawText(drawRect, itemOption.text, textOpt);
        painter->restore();
    }

  private:
    mutable bool m_suppressBaseText = false;
};

class TableWordWrapWatcher : public QObject
{
  public:
    TableWordWrapWatcher(QTableView *table, int minRowHeight)
        : QObject(table), m_table(table), m_minRowHeight(minRowHeight)
    {
        m_timer.setSingleShot(true);
        m_timer.setInterval(0);
        connect(&m_timer, &QTimer::timeout, this, [this] { reflow(); });
        table->installEventFilter(this);
        if (table->viewport())
            table->viewport()->installEventFilter(this);
        if (auto *header = table->horizontalHeader())
            connect(header, &QHeaderView::sectionResized, this, [this] { invalidateAll(); });
        connect(table->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
            if (m_scope == TableWrapScope::VisibleRows)
                schedule();
        });
        hookModel(table->model());
    }

    void configure(int minRowHeight, TableWrapScope scope)
    {
        if (m_minRowHeight != minRowHeight || m_scope != scope) {
            m_minRowHeight = minRowHeight;
            m_scope = scope;
            invalidateAll();
        }
    }

    void hookModel(QAbstractItemModel *model)
    {
        if (m_model == model)
            return;
        if (m_model)
            disconnect(m_model, nullptr, this, nullptr);
        m_model = model;
        m_measuredRows.clear();
        if (!model)
            return;
        connect(model, &QAbstractItemModel::rowsInserted, this, [this] { invalidateAll(); });
        connect(model, &QAbstractItemModel::rowsRemoved, this, [this] { invalidateAll(); });
        connect(model, &QAbstractItemModel::dataChanged, this,
                [this](const QModelIndex &topLeft, const QModelIndex &bottomRight) {
                    if (!topLeft.isValid() || !bottomRight.isValid()) {
                        invalidateAll();
                        return;
                    }
                    const int lo = std::max(0, topLeft.row());
                    const int hi = std::min(int(m_measuredRows.size()) - 1, bottomRight.row());
                    for (int r = lo; r <= hi; ++r)
                        m_measuredRows.clearBit(r);
                    schedule();
                });
        connect(model, &QAbstractItemModel::layoutChanged, this, [this] { invalidateAll(); });
        connect(model, &QAbstractItemModel::modelReset, this, [this] { invalidateAll(); });
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        const auto type = event->type();
        if (type == QEvent::Show || type == QEvent::Resize || type == QEvent::FontChange ||
            type == QEvent::StyleChange) {
            if (m_table)
                hookModel(m_table->model());
            invalidateAll();
        }
        return false;
    }

  private:
    void invalidateAll()
    {
        m_measuredRows.clear();
        schedule();
    }

    void schedule()
    {
        if (m_table && m_table->isVisible() && !m_timer.isActive())
            m_timer.start();
    }

    void reflow()
    {
        if (!m_table || !m_table->isVisible() || !m_table->model())
            return;
        hookModel(m_table->model());
        auto *vHeader = m_table->verticalHeader();
        if (!vHeader)
            return;
        const int rows = m_table->model()->rowCount();
        const int cols = m_table->model()->columnCount();
        if (m_measuredRows.size() != rows)
            m_measuredRows.resize(rows);
        int first = 0;
        int end = rows;
        if (m_scope == TableWrapScope::VisibleRows) {
            // Bound measurement by viewport size even when rows shrink after a column resize.
            const int height = m_table->viewport()->height();
            first = std::max(0, m_table->rowAt(0));
            end = std::min(rows, first + height / std::max(1, m_minRowHeight) + 2);
        }
        QStyleOptionViewItem opt;
        opt.initFrom(m_table);
        opt.widget = m_table;
        opt.features |= QStyleOptionViewItem::WrapText;
        opt.textElideMode = Qt::ElideNone;
        for (int r = first; r < end; ++r) {
            if (r >= m_measuredRows.size())
                return;
            if (m_table->isRowHidden(r) || m_measuredRows.testBit(r))
                continue;
            int h = m_minRowHeight;
            for (int c = 0; c < cols; ++c) {
                if (m_table->isColumnHidden(c))
                    continue;
                const int colW = m_table->columnWidth(c);
                if (colW <= 0)
                    continue;
                const QModelIndex idx = m_table->model()->index(r, c);
                if (QWidget *editor = m_table->indexWidget(idx))
                    h = std::max(h, editor->sizeHint().height() + 4);
                opt.rect = QRect(0, 0, colW, m_minRowHeight);
                h = std::max(h, m_table->itemDelegateForIndex(idx)->sizeHint(opt, idx).height());
            }
            if (vHeader->sectionSize(r) != h)
                vHeader->resizeSection(r, h);
            if (r >= m_measuredRows.size())
                return;
            m_measuredRows.setBit(r, true);
        }
    }

    QPointer<QTableView> m_table;
    QPointer<QAbstractItemModel> m_model;
    QTimer m_timer;
    QBitArray m_measuredRows;
    int m_minRowHeight = 36;
    TableWrapScope m_scope = TableWrapScope::AllRows;
};

} // namespace

void installWrappingTableDelegate(QTableView *table)
{
    if (!table || table->property("_fhmiWrapDelegateInstalled").toBool())
        return;
    table->setProperty("_fhmiWrapDelegateInstalled", true);
    table->setWordWrap(true);
    table->setTextElideMode(Qt::ElideNone);
    table->setItemDelegate(new WrappingTableDelegate(table));
    if (auto *header = table->horizontalHeader()) {
        header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        // Match the left inset used by itemTextRect() for plain cells.
        const QString qss =
            QStringLiteral("QHeaderView::section:horizontal { padding-left: 12px; padding-right: 8px; }");
        FluentQt::FluentStyleSheet::setCustomStyleSheet(header, qss, qss);
    }
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    for (auto *delegate : table->findChildren<FluentQt::SmoothScrollDelegate *>(Qt::FindDirectChildrenOnly))
        delegate->setSmoothMode(FluentQt::SmoothMode::NoSmooth);
    new TableWheelFilter(table);
}

void enableTableWordWrap(QTableView *table, int minRowHeight, TableWrapScope scope)
{
    if (!table)
        return;
    installWrappingTableDelegate(table);
    if (auto *vHeader = table->verticalHeader()) {
        vHeader->setMinimumSectionSize(minRowHeight);
        vHeader->setDefaultSectionSize(minRowHeight);
        vHeader->setSectionResizeMode(QHeaderView::Fixed);
    }
    auto *watcher = static_cast<TableWordWrapWatcher *>(
        table->findChild<QObject *>(QStringLiteral("_fhmiWordWrapWatcher"), Qt::FindDirectChildrenOnly));
    if (!watcher) {
        watcher = new TableWordWrapWatcher(table, minRowHeight);
        watcher->setObjectName(QStringLiteral("_fhmiWordWrapWatcher"));
    }
    watcher->configure(minRowHeight, scope);
}

void configureTablePanel(FluentQt::TableWidget *table, int rowHeight)
{
    table->setBorderVisible(true);
    table->setBorderRadius(6);
    table->setShowGrid(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    table->verticalHeader()->hide();
    enableTableWordWrap(table, rowHeight);
}

void setEditorTableCell(FluentQt::TableWidget *table, int row, int column, QWidget *editor, Qt::Alignment alignment)
{
    auto *cell = new QWidget(table);
    auto *layout = new QHBoxLayout(cell);
    layout->setContentsMargins(column == 0 ? 12 : 4, 3, column + 1 == table->columnCount() ? 8 : 4, 3);
    layout->addWidget(editor, 1, alignment);
    table->setCellWidget(row, column, cell);
}

QWidget *editorTableCell(const FluentQt::TableWidget *table, int row, int column)
{
    return table->cellWidget(row, column)->layout()->itemAt(0)->widget();
}

QColor chooseColor(const QColor &initial, const QString &title, QWidget *parent)
{
    FluentQt::ColorDialog dialog(initial.isValid() ? initial : QColor(Qt::white), title, visibleWindow(parent));
    dialog.yesButton()->setText(QCoreApplication::translate("fhmi", "确定"));
    dialog.yesButton()->setDefault(true);
    dialog.yesButton()->setFocus();
    dialog.cancelButton()->setText(QCoreApplication::translate("fhmi", "取消"));
    return dialog.exec() == QDialog::Accepted ? dialog.color() : QColor();
}

QIcon iconFromFile(const QString &path)
{
    QIcon icon;
    if (path.isEmpty()) {
        return icon;
    }
    QImageReader reader(path);
    for (int i = 0; i < std::max(1, reader.imageCount()); ++i) {
        if (i > 0 && !reader.jumpToImage(i)) {
            break;
        }
        const QImage image = reader.read();
        if (!image.isNull()) {
            icon.addPixmap(QPixmap::fromImage(image));
        }
    }
    return icon;
}

void addValueItems(FluentQt::ComboBox *combo, const QStringList &values)
{
    for (const QString &value : values) {
        combo->addItem(translated(value), QIcon(), value);
    }
}

void showInheritedParser(FluentQt::ComboBox *combo, const QString &projectType)
{
    const int index = combo->findData(LinkParser::Inherit);
    if (index < 0)
        return;
    QString name = projectType;
    if (projectType == QLatin1String("modbus"))
        name = QStringLiteral("Modbus RTU");
    else if (projectType == QLatin1String("modbus_tcp"))
        name = QStringLiteral("Modbus TCP");
    else if (projectType == QLatin1String("modbus_ascii"))
        name = QStringLiteral("Modbus ASCII");
    else if (projectType == QLatin1String("line"))
        name = QCoreApplication::translate("fhmi", "文本");
    combo->setItemText(index, QCoreApplication::translate("fhmi", "跟随工程（%1）").arg(name));
}

QString selectedValue(const FluentQt::ComboBox *combo)
{
    return combo->currentIndex() < 0 ? QString() : combo->currentData().toString();
}

bool selectValue(FluentQt::ComboBox *combo, const QString &value)
{
    const int index = combo->findData(value);
    if (index >= 0) {
        combo->setCurrentIndex(index);
    }
    return index >= 0;
}

FluentQt::EditableComboBox *createSerialBaudEditor(QWidget *parent)
{
    auto *editor = new FluentQt::EditableComboBox(parent);
    editor->addItems({QStringLiteral("9600"), QStringLiteral("19200"), QStringLiteral("38400"),
                      QStringLiteral("57600"), QStringLiteral("115200"), QStringLiteral("230400"),
                      QStringLiteral("460800"), QStringLiteral("921600")});
    auto *validator = new QIntValidator(1, std::numeric_limits<qint32>::max(), editor);
    QLocale locale = QLocale::c();
    locale.setNumberOptions(locale.numberOptions() | QLocale::RejectGroupSeparator);
    validator->setLocale(locale);
    editor->setValidator(validator);
    fluentToolTip(editor, QCoreApplication::translate("fhmi", "选择常用波特率或输入正整数（bps）"));
    QObject::connect(editor, &FluentQt::EditableComboBox::currentTextChanged, editor,
                     [editor] { editor->setError(!editor->hasAcceptableInput()); });
    return editor;
}

bool ConnectionErrorNotice::shouldShow(const QString &message, int durationMs)
{
    if (m_shownAt.isValid() && m_message == message && m_shownAt.elapsed() < durationMs)
        return false;
    m_message = message;
    m_shownAt.start();
    return true;
}

} // namespace fhmi
