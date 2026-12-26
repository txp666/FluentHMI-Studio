#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QStringList>
#include <QtGui/QColor>
#include <QtGui/QIcon>

class QAbstractButton;
class QAbstractScrollArea;
class QTableView;
class QWidget;

namespace FluentQt {
class ComboBox;
class EditableComboBox;
class TableWidget;
}

namespace fhmi {

// Keeps an icon button square and exactly as tall as the field beside it (a refresh button
// next to a combo box, a browse button next to a path field), following the field's real
// height rather than a guess made before styles apply. Also drops Fluent's tool-button
// padding and 32 px minimum, which would push the icon off centre at that size.
void keepSquareBeside(QAbstractButton *button, QWidget *field);

// Matches extra dialog action buttons (e.g. "Skip", "Don't save") to FluentQtWidgets 0.3.3's
// 32 px MessageBoxBase / DialogActionLayout action buttons.
void initExtraDialogButton(QAbstractButton *button);

// Repairs QTBUG-151308 (1 px spinbox edit field) when running against Qt 6.12.0; no-op on Qt 6.12.1+.
void installSpinBoxGeometryFix();

// Installs one Fluent tooltip filter on the widget. Set text here or update it later with setToolTip().
void fluentToolTip(QWidget *widget, const QString &text = QString());

// Uses the same Fluent picker as the settings page. Cancelling returns an invalid color.
QColor chooseColor(const QColor &initial, const QString &title, QWidget *parent);

// Returns the real top-level window for dialogs opened from a runtime widget (unwrapping the
// QGraphicsProxyWidget host used by the scaled standalone player).
QWidget *visibleWindow(QWidget *widget);

void requestWindowActivation(QWidget *window);

// Converts Shift+wheel or Ctrl+wheel over a scroll area's viewport into horizontal scrolling,
// so wide tables (such as the CAN monitor and data tables) can be scrolled sideways with the wheel.
void enableHorizontalWheelScroll(QAbstractScrollArea *area);

// Shared appearance for single-selection tables in panels and dialogs.
void installWrappingTableDelegate(QTableView *table);
enum class TableWrapScope { AllRows, VisibleRows };
void enableTableWordWrap(QTableView *table, int minRowHeight = 36, TableWrapScope scope = TableWrapScope::AllRows);
void configureTablePanel(FluentQt::TableWidget *table, int rowHeight = 38);
void setEditorTableCell(FluentQt::TableWidget *table, int row, int column, QWidget *editor, Qt::Alignment alignment = {});
QWidget *editorTableCell(const FluentQt::TableWidget *table, int row, int column);

// An image file as an icon, every size an .ico holds included, or a null icon when it cannot be read.
// QIcon(path) decodes a JPEG at the size asked for, squashing a photo that is not square.
QIcon iconFromFile(const QString &path);

// Fills a combo box with .uidp values: each item shows the value translated and keeps the value itself as its
// data, so read it back with selectedValue(), never from the text.
void addValueItems(FluentQt::ComboBox *combo, const QStringList &values);
// The value of the current item, or an empty string when nothing is selected.
QString selectedValue(const FluentQt::ComboBox *combo);
// Selects the item holding `value` and returns whether there is one.
bool selectValue(FluentQt::ComboBox *combo, const QString &value);
void showInheritedParser(FluentQt::ComboBox *combo, const QString &projectType);

FluentQt::EditableComboBox *createSerialBaudEditor(QWidget *parent);

// Keep one copy of the same error visible for the lifetime of a notification.
class ConnectionErrorNotice
{
  public:
    bool shouldShow(const QString &message, int durationMs);
    void clear() { m_shownAt.invalidate(); }

  private:
    QString m_message;
    QElapsedTimer m_shownAt;
};

} // namespace fhmi
