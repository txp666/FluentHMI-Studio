#include "designer/industrial_state_editor.h"

#include "core/i18n.h"
#include "core/project_logic.h"
#include "core/value_text.h"
#include "runtime/app_dialog.h"
#include "runtime/hmi_widget.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/industrial_widget.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QCollator>
#include <QtCore/QCoreApplication>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtGui/QPainter>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace fhmi {
namespace {

QString tr(const char *s) { return QCoreApplication::translate("fhmi", s); }

QString formatHexBadge(int value, int bitWidth)
{
    const int digits = bitWidth > 4 ? 2 : (bitWidth > 0 ? 2 : 2);
    return QStringLiteral("0x%1").arg(QString::number(std::max(0, value), 16).rightJustified(digits, QLatin1Char('0')).toUpper());
}

QIcon colorSwatchIcon(const QString &hex)
{
    QPixmap image(20, 20);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    const QColor color(hex);
    painter.setPen(QColor("#808080"));
    painter.setBrush(color.isValid() ? color : Qt::transparent);
    painter.drawRoundedRect(QRectF(2, 2, 15, 15), 3, 3);
    painter.end();
    return QIcon(image);
}

QVariant parsePreviewToken(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return {};
    bool ok = false;
    if (trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        const qulonglong v = trimmed.mid(2).toULongLong(&ok, 16);
        if (ok)
            return QVariant::fromValue(qlonglong(v));
    } else if (trimmed.startsWith(QLatin1String("0b"), Qt::CaseInsensitive)) {
        const qulonglong v = trimmed.mid(2).toULongLong(&ok, 2);
        if (ok)
            return QVariant::fromValue(qlonglong(v));
    }
    const double d = trimmed.toDouble(&ok);
    if (ok)
        return d;
    return trimmed;
}

class StateMapDialog final : public AppDialog
{
  public:
    StateMapDialog(const QString &typeName, const IndustrialCapabilities &caps, const QJsonObject &properties,
                   const QJsonObject &enumTables, QWidget *parent)
        : AppDialog(tr("状态码映射"), parent), m_typeName(typeName), m_caps(caps), m_properties(properties),
          m_enumTables(enumTables)
    {
        setObjectName(QStringLiteral("industrialStateMapDialog"));
        setPreferredSize({760, 580});

        QStringList poses;
        for (int i = 0; i < caps.states.size(); ++i)
            poses.append(QStringLiteral("%1=%2").arg(i).arg(caps.states.at(i)));
        auto *ref = new FluentQt::CaptionLabel(
            tr("内置姿态：%1；-1=数据异常。条件支持十进制、0x十六进制、区间(10..20)、比较(>=5)、位掩码(&0x04)、文本或通配符(*)，逗号分隔。")
                .arg(poses.join(QStringLiteral(" · "))),
            this);
        ref->setWordWrap(true);
        viewLayout()->addWidget(ref);

        m_table = new FluentQt::TableWidget(this);
        m_table->setObjectName(QStringLiteral("industrialStateMapTable"));
        configureTablePanel(m_table, 40);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(4);
        m_table->setHorizontalHeaderLabels(
            {tr("设备原始值 / 条件"), tr("对应控件姿态"), tr("自定义文字（可选）"), tr("颜色（可选）")});
        auto *header = m_table->horizontalHeader();
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        header->setSectionResizeMode(1, QHeaderView::Interactive);
        header->resizeSection(1, 165);
        header->setSectionResizeMode(2, QHeaderView::Stretch);
        header->setSectionResizeMode(3, QHeaderView::Interactive);
        header->resizeSection(3, 130);
        viewLayout()->addWidget(m_table, 1);

        auto *actions = new QHBoxLayout;
        auto *addBtn = new FluentQt::PushButton(tr("添加规则"), this);
        auto *delBtn = new FluentQt::PushButton(tr("删除"), this);
        auto *upBtn = new FluentQt::PushButton(tr("上移"), this);
        auto *downBtn = new FluentQt::PushButton(tr("下移"), this);
        auto *genBtn = new FluentQt::PushButton(tr("生成默认 0–%1").arg(caps.sampleMaximum), this);
        actions->addWidget(addBtn);
        actions->addWidget(delBtn);
        actions->addWidget(upBtn);
        actions->addWidget(downBtn);
        actions->addWidget(genBtn);
        if (!enumTables.isEmpty()) {
            auto *importBtn = new FluentQt::PushButton(tr("从工程枚举导入…"), this);
            actions->addWidget(importBtn);
            connect(importBtn, &QPushButton::clicked, this, [this, importBtn] { showEnumImportMenu(importBtn); });
        }
        actions->addStretch();
        viewLayout()->addLayout(actions);

        auto *previewRow = new QHBoxLayout;
        previewRow->addWidget(new FluentQt::BodyLabel(tr("试输入值"), this));
        m_sampleInput = new FluentQt::LineEdit(this);
        m_sampleInput->setObjectName(QStringLiteral("stateMapPreviewInput"));
        m_sampleInput->setPlaceholderText(tr("如 16、0x10 或 FAULT"));
        m_sampleInput->setMaximumWidth(150);
        previewRow->addWidget(m_sampleInput);
        m_preview = dynamic_cast<IndustrialWidget *>(createHmiWidget(typeName, properties, this));
        if (m_preview) {
            m_preview->setFixedSize(190, 118);
            previewRow->addWidget(m_preview);
        }
        m_previewStatus = new FluentQt::BodyLabel(this);
        m_previewStatus->setWordWrap(true);
        previewRow->addWidget(m_previewStatus, 1);
        viewLayout()->addLayout(previewRow);

        m_problem = new FluentQt::BodyLabel(this);
        m_problem->setWordWrap(true);
        m_problem->setTextColor(FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Light),
                                FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Dark));
        m_problem->hide();
        viewLayout()->addWidget(m_problem);

        const auto rules = properties.value(QStringLiteral("stateMap")).toArray();
        for (const auto &entry : rules) {
            const auto obj = entry.toObject();
            addRow(obj.value(QStringLiteral("match")).toString(), obj.value(QStringLiteral("state")).toInt(0),
                   obj.value(QStringLiteral("label")).toString(), obj.value(QStringLiteral("color")).toString());
        }
        if (m_table->rowCount() > 0) {
            const QString firstMatch =
                rules.first().toObject().value(QStringLiteral("match")).toString().section(QLatin1Char(','), 0, 0).trimmed();
            m_sampleInput->setText(firstMatch);
        } else {
            m_sampleInput->setText(QString::number(int(caps.sampleDefault)));
        }

        connect(addBtn, &QPushButton::clicked, this, [this] {
            addRow(QString(), 0, QString(), QString());
            updatePreview();
        });
        connect(delBtn, &QPushButton::clicked, this, [this] {
            const int row = m_table->currentRow();
            if (row >= 0) {
                m_table->removeRow(row);
                updatePreview();
            }
        });
        connect(upBtn, &QPushButton::clicked, this, [this] { moveRow(-1); });
        connect(downBtn, &QPushButton::clicked, this, [this] { moveRow(1); });
        connect(genBtn, &QPushButton::clicked, this, [this] {
            m_table->setRowCount(0);
            for (int i = 0; i < m_caps.states.size(); ++i)
                addRow(QString::number(i), i, QString(), QString());
            updatePreview();
        });
        connect(m_sampleInput, &QLineEdit::textChanged, this, [this] { updatePreview(); });

        setValidator([this] {
            const auto arr = currentRules();
            const QString error = validateIndustrialStateMap(arr, m_caps.sampleMaximum);
            m_problem->setText(error);
            m_problem->setVisible(!error.isEmpty());
            return error.isEmpty();
        });
        updatePreview();
    }

    QJsonArray currentRules() const
    {
        QJsonArray arr;
        for (int row = 0; row < m_table->rowCount(); ++row) {
            auto *matchEdit = qobject_cast<QLineEdit *>(m_table->cellWidget(row, 0));
            auto *stateCombo = qobject_cast<FluentQt::ComboBox *>(m_table->cellWidget(row, 1));
            auto *labelEdit = qobject_cast<QLineEdit *>(m_table->cellWidget(row, 2));
            auto *colorRow = m_table->cellWidget(row, 3);
            auto *colorEdit = colorRow ? colorRow->findChild<QLineEdit *>() : nullptr;
            QJsonObject obj;
            obj.insert(QStringLiteral("match"), matchEdit ? matchEdit->text().trimmed() : QString());
            obj.insert(QStringLiteral("state"), stateCombo ? stateCombo->currentData().toInt() : 0);
            const QString label = labelEdit ? labelEdit->text().trimmed() : QString();
            if (!label.isEmpty())
                obj.insert(QStringLiteral("label"), label);
            const QString color = colorEdit ? colorEdit->text().trimmed() : QString();
            if (!color.isEmpty())
                obj.insert(QStringLiteral("color"), color);
            arr.append(obj);
        }
        return arr;
    }

  private:
    void addRow(const QString &match, int state, const QString &label, const QString &color)
    {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto *matchEdit = new FluentQt::LineEdit(m_table);
        matchEdit->setText(match);
        matchEdit->setPlaceholderText(tr("如 0x10、1..3、&0x04"));
        connect(matchEdit, &QLineEdit::textChanged, this, [this] { updatePreview(); });
        m_table->setCellWidget(row, 0, matchEdit);

        auto *stateCombo = new FluentQt::ComboBox(m_table);
        for (int i = 0; i < m_caps.states.size(); ++i)
            stateCombo->addItem(QStringLiteral("%1 · %2").arg(i).arg(m_caps.states.at(i)), {}, i);
        stateCombo->addItem(tr("-1 · 数据异常"), {}, -1);
        const int idx = stateCombo->findData(state);
        stateCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        connect(stateCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this] { updatePreview(); });
        m_table->setCellWidget(row, 1, stateCombo);

        auto *labelEdit = new FluentQt::LineEdit(m_table);
        labelEdit->setText(label);
        labelEdit->setPlaceholderText(tr("默认状态名"));
        connect(labelEdit, &QLineEdit::textChanged, this, [this] { updatePreview(); });
        m_table->setCellWidget(row, 2, labelEdit);

        auto *colorCell = new QWidget(m_table);
        auto *colorLayout = new QHBoxLayout(colorCell);
        colorLayout->setContentsMargins(2, 2, 2, 2);
        colorLayout->setSpacing(4);
        auto *colorEdit = new FluentQt::LineEdit(colorCell);
        colorEdit->setText(color);
        colorEdit->setPlaceholderText(QStringLiteral("#RRGGBB"));
        auto *pick = new FluentQt::ToolButton(colorCell);
        pick->setIcon(colorSwatchIcon(color));
        keepSquareBeside(pick, colorEdit);
        colorLayout->addWidget(colorEdit, 1);
        colorLayout->addWidget(pick);
        connect(colorEdit, &QLineEdit::textChanged, this, [this, pick](const QString &c) {
            pick->setIcon(colorSwatchIcon(c));
            updatePreview();
        });
        connect(pick, &QToolButton::clicked, this, [this, colorEdit] {
            const QColor chosen = chooseColor(QColor(colorEdit->text()), tr("选择状态颜色"), this);
            if (chosen.isValid())
                colorEdit->setText(chosen.name());
        });
        m_table->setCellWidget(row, 3, colorCell);
        m_table->setCurrentCell(row, 0);
    }

    void moveRow(int delta)
    {
        const int row = m_table->currentRow();
        const int target = row + delta;
        if (row < 0 || target < 0 || target >= m_table->rowCount())
            return;
        auto rules = currentRules();
        const auto moved = rules.at(row);
        rules.removeAt(row);
        rules.insert(target, moved);
        m_table->setRowCount(0);
        for (const auto &entry : rules) {
            const auto obj = entry.toObject();
            addRow(obj.value(QStringLiteral("match")).toString(), obj.value(QStringLiteral("state")).toInt(0),
                   obj.value(QStringLiteral("label")).toString(), obj.value(QStringLiteral("color")).toString());
        }
        m_table->setCurrentCell(target, 0);
        updatePreview();
    }

    void showEnumImportMenu(QWidget *anchor)
    {
        auto *menu = new FluentQt::RoundMenu(this);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        for (const auto &name : m_enumTables.keys()) {
            connect(menu->addAction(name), &QAction::triggered, this, [this, name] {
                const auto entries = orderedEnumEntries(m_enumTables.value(name).toString());
                if (entries.isEmpty())
                    return;
                m_table->setRowCount(0);
                for (int i = 0; i < entries.size(); ++i) {
                    const int pose = std::min(i, std::max(0, m_caps.sampleMaximum));
                    addRow(entries.at(i).code, pose, entries.at(i).display.text, entries.at(i).display.color);
                }
                updatePreview();
            });
        }
        menu->exec(anchor->mapToGlobal(QPoint(0, anchor->height())), true);
    }

    void updatePreview()
    {
        const auto rules = currentRules();
        const QString error = validateIndustrialStateMap(rules, m_caps.sampleMaximum);
        m_problem->setText(error);
        m_problem->setVisible(!error.isEmpty());
        if (!m_preview)
            return;
        QJsonObject props = m_properties;
        props.insert(QStringLiteral("stateMap"), rules);
        m_preview->setProperties(props);
        const QVariant raw = parsePreviewToken(m_sampleInput->text());
        if (raw.isValid()) {
            m_preview->previewInput(raw);
            m_previewStatus->setText(tr("预览结果：%1").arg(m_preview->readingText()));
        } else {
            m_previewStatus->setText(tr("输入一个设备数值以测试匹配结果"));
        }
    }

    QString m_typeName;
    IndustrialCapabilities m_caps;
    QJsonObject m_properties;
    QJsonObject m_enumTables;
    FluentQt::TableWidget *m_table = nullptr;
    FluentQt::LineEdit *m_sampleInput = nullptr;
    IndustrialWidget *m_preview = nullptr;
    FluentQt::BodyLabel *m_previewStatus = nullptr;
    FluentQt::BodyLabel *m_problem = nullptr;
};

class BmsCellPointsDialog final : public AppDialog
{
  public:
    BmsCellPointsDialog(const QJsonArray &currentPoints, const QJsonObject &logic, QWidget *parent)
        : AppDialog(tr("选择 BMS 单体电压数据点"), parent)
    {
        setObjectName(QStringLiteral("bmsCellPointsDialog"));
        setPreferredSize({640, 540});

        for (const auto &v : currentPoints) {
            const QString name = v.toString();
            if (!name.isEmpty() && !m_selectedOrder.contains(name))
                m_selectedOrder.append(name);
        }
        for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
            const auto obj = entry.toObject();
            const QString name = obj.value(QStringLiteral("name")).toString();
            if (!name.isEmpty())
                m_allPoints.append({name, dataPointGroup(obj)});
        }

        auto *filterRow = new QHBoxLayout;
        m_search = new FluentQt::LineEdit(this);
        m_search->setPlaceholderText(tr("按前缀或名称筛选（如 Cell_）"));
        m_group = new FluentQt::ComboBox(this);
        m_group->addItem(tr("全部分类"), {}, QString());
        for (const auto &g : dataPointGroups(logic))
            m_group->addItem(g, {}, g);
        filterRow->addWidget(m_search, 1);
        filterRow->addWidget(m_group);
        viewLayout()->addLayout(filterRow);

        auto *actions = new QHBoxLayout;
        auto *selectAll = new FluentQt::PushButton(tr("全选当前筛选"), this);
        auto *clearBtn = new FluentQt::PushButton(tr("清空"), this);
        auto *sortBtn = new FluentQt::PushButton(tr("按自然序号排序 (C1..Cn)"), this);
        m_summary = new FluentQt::CaptionLabel(this);
        actions->addWidget(selectAll);
        actions->addWidget(clearBtn);
        actions->addWidget(sortBtn);
        actions->addStretch();
        actions->addWidget(m_summary);
        viewLayout()->addLayout(actions);

        m_table = new FluentQt::TableWidget(this);
        configureTablePanel(m_table, 36);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(3);
        m_table->setHorizontalHeaderLabels({tr("单体序号"), tr("数据点名称"), tr("分类")});
        auto *header = m_table->horizontalHeader();
        header->setSectionResizeMode(0, QHeaderView::Interactive);
        header->resizeSection(0, 96);
        header->setSectionResizeMode(1, QHeaderView::Stretch);
        header->setSectionResizeMode(2, QHeaderView::Interactive);
        header->resizeSection(2, 130);
        viewLayout()->addWidget(m_table, 1);

        connect(m_search, &QLineEdit::textChanged, this, [this] { rebuildTable(); });
        connect(m_group, &FluentQt::ComboBox::currentIndexChanged, this, [this] { rebuildTable(); });
        connect(selectAll, &QPushButton::clicked, this, [this] {
            for (const auto &[name, group] : visiblePoints()) {
                Q_UNUSED(group);
                if (!m_selectedOrder.contains(name))
                    m_selectedOrder.append(name);
            }
            rebuildTable();
        });
        connect(clearBtn, &QPushButton::clicked, this, [this] {
            m_selectedOrder.clear();
            rebuildTable();
        });
        connect(sortBtn, &QPushButton::clicked, this, [this] {
            QCollator collator;
            collator.setNumericMode(true);
            std::sort(m_selectedOrder.begin(), m_selectedOrder.end(),
                      [&collator](const QString &a, const QString &b) { return collator.compare(a, b) < 0; });
            rebuildTable();
        });
        connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
            if (m_rebuilding || !item || item->column() != 0)
                return;
            const QString name = item->data(Qt::UserRole).toString();
            const bool checked = item->checkState() == Qt::Checked;
            if (checked && !m_selectedOrder.contains(name))
                m_selectedOrder.append(name);
            else if (!checked)
                m_selectedOrder.removeAll(name);
            refreshIndices();
        });
        rebuildTable();
    }

    QJsonArray selectedPoints() const { return QJsonArray::fromStringList(m_selectedOrder); }

  private:
    QList<QPair<QString, QString>> visiblePoints() const
    {
        const QString query = m_search->text().trimmed();
        const QString chosenGroup = m_group->currentData().toString();
        QList<QPair<QString, QString>> list;
        for (const auto &pt : m_allPoints) {
            if (!chosenGroup.isEmpty() && pt.second != chosenGroup)
                continue;
            if (!query.isEmpty() && !pt.first.contains(query, Qt::CaseInsensitive))
                continue;
            list.append(pt);
        }
        return list;
    }

    void refreshIndices()
    {
        m_rebuilding = true;
        for (int row = 0; row < m_table->rowCount(); ++row) {
            auto *check = m_table->item(row, 0);
            if (!check)
                continue;
            const int pos = int(m_selectedOrder.indexOf(check->data(Qt::UserRole).toString()));
            check->setText(pos >= 0 ? QStringLiteral("C%1").arg(pos + 1) : QString());
        }
        m_summary->setText(tr("已选 %1 节").arg(m_selectedOrder.size()));
        m_rebuilding = false;
    }

    void rebuildTable()
    {
        m_rebuilding = true;
        const auto rows = visiblePoints();
        m_table->setRowCount(int(rows.size()));
        for (int i = 0; i < rows.size(); ++i) {
            const QString &name = rows.at(i).first;
            const QString &group = rows.at(i).second;
            const int pos = int(m_selectedOrder.indexOf(name));
            auto *check = new QTableWidgetItem(pos >= 0 ? QStringLiteral("C%1").arg(pos + 1) : QString());
            check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            check->setCheckState(pos >= 0 ? Qt::Checked : Qt::Unchecked);
            check->setData(Qt::UserRole, name);
            m_table->setItem(i, 0, check);
            m_table->setItem(i, 1, new QTableWidgetItem(name));
            m_table->setItem(i, 2, new QTableWidgetItem(group));
        }
        m_summary->setText(tr("已选 %1 节").arg(m_selectedOrder.size()));
        m_rebuilding = false;
    }

    QList<QPair<QString, QString>> m_allPoints;
    QStringList m_selectedOrder;
    FluentQt::LineEdit *m_search = nullptr;
    FluentQt::ComboBox *m_group = nullptr;
    FluentQt::CaptionLabel *m_summary = nullptr;
    FluentQt::TableWidget *m_table = nullptr;
    bool m_rebuilding = false;
};

} // namespace

QWidget *createIndustrialValueEditor(const QString &typeName, const IndustrialCapabilities &caps,
                                     const QJsonObject &properties, const QJsonValue &value, QWidget *parent,
                                     const std::function<void(const QJsonValue &)> &commit)
{
    const int current = std::clamp(value.toInt(int(caps.sampleDefault)), 0, std::max(0, caps.sampleMaximum));

    if (caps.supportsStateMap && !caps.states.isEmpty()) {
        auto *box = new FluentQt::ComboBox(parent);
        box->setObjectName(QStringLiteral("industrialStateValueCombo"));
        for (int i = 0; i < caps.states.size(); ++i)
            box->addItem(QStringLiteral("%1 · %2").arg(i).arg(caps.states.at(i)), {}, i);
        box->setCurrentIndex(std::clamp(current, 0, int(caps.states.size()) - 1));
        QObject::connect(box, &FluentQt::ComboBox::currentIndexChanged, box, [box, commit](int) {
            commit(box->currentData().toInt());
        });
        return box;
    }

    if (caps.mode == QLatin1String("flags") || caps.mode == QLatin1String("bits")) {
        auto *container = new QWidget(parent);
        container->setObjectName(QStringLiteral("industrialBitFlagsEditor"));
        auto *outer = new QVBoxLayout(container);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(6);

        auto *top = new QHBoxLayout;
        top->setContentsMargins(0, 0, 0, 0);
        top->setSpacing(6);
        auto *spin = new FluentQt::SpinBox(container);
        spin->setRange(0, std::max(0, caps.sampleMaximum));
        spin->setValue(current);
        spin->setKeyboardTracking(false);
        auto *hexLabel = new FluentQt::CaptionLabel(formatHexBadge(current, caps.bitWidth), container);
        hexLabel->setObjectName(QStringLiteral("industrialBitHexBadge"));
        top->addWidget(spin, 1);
        top->addWidget(hexLabel);
        outer->addLayout(top);

        auto *grid = new QGridLayout;
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        auto *checks = new QList<FluentQt::CheckBox *>;
        QObject::connect(container, &QObject::destroyed, [checks] { delete checks; });
        for (int b = 0; b < caps.bitWidth; ++b) {
            const int mask = 1 << b;
            QString bitName;
            if (caps.mode == QLatin1String("flags") && b < caps.flags.size())
                bitName = caps.flags.at(b);
            else if (caps.mode == QLatin1String("bits") && mask < caps.states.size())
                bitName = caps.states.at(mask);
            else
                bitName = QStringLiteral("B%1").arg(b);
            auto *cb = new FluentQt::CheckBox(QStringLiteral("B%1(%2) %3").arg(b).arg(mask).arg(bitName), container);
            cb->setObjectName(QStringLiteral("industrialBitCheck_%1").arg(b));
            cb->setChecked((current & mask) != 0);
            checks->append(cb);
            grid->addWidget(cb, b / 2, b % 2);
            QObject::connect(cb, &QCheckBox::toggled, container, [spin, hexLabel, checks, bw = caps.bitWidth, commit] {
                int combined = 0;
                for (int i = 0; i < checks->size(); ++i)
                    if (checks->at(i)->isChecked())
                        combined |= (1 << i);
                const QSignalBlocker block(spin);
                spin->setValue(combined);
                hexLabel->setText(formatHexBadge(combined, bw));
                commit(combined);
            });
        }
        outer->addLayout(grid);

        QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), container,
                         [hexLabel, checks, bw = caps.bitWidth, commit](int v) {
                             hexLabel->setText(formatHexBadge(v, bw));
                             for (int i = 0; i < checks->size(); ++i) {
                                 const QSignalBlocker block(checks->at(i));
                                 checks->at(i)->setChecked((v & (1 << i)) != 0);
                             }
                             commit(v);
                         });
        return container;
    }

    if (caps.mode == QLatin1String("byte")) {
        const bool sevenSeg = typeName == QLatin1String("SevenSegmentDisplay");
        const bool hexDigitMode =
            sevenSeg && properties.value(QStringLiteral("segmentMode")).toString() ==
                            QStringLiteral("十六进制数字(0-F)"); // i18n: value
        if (hexDigitMode) {
            auto *box = new FluentQt::ComboBox(parent);
            box->setObjectName(QStringLiteral("industrialSevenSegDigitCombo"));
            for (int d = 0; d < 16; ++d) {
                const QString hex = QString::number(d, 16).toUpper();
                box->addItem(d < 10 ? QStringLiteral("%1 (0x%2)").arg(d).arg(hex)
                                    : QStringLiteral("%1 · %2 (0x%2)").arg(d).arg(hex),
                             {}, d);
            }
            box->setCurrentIndex(std::clamp(current, 0, 15));
            QObject::connect(box, &FluentQt::ComboBox::currentIndexChanged, box,
                             [box, commit](int) { commit(box->currentData().toInt()); });
            return box;
        }

        auto *container = new QWidget(parent);
        auto *outer = new QVBoxLayout(container);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(6);

        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        auto *spin = new FluentQt::SpinBox(container);
        spin->setRange(0, std::max(0, caps.sampleMaximum));
        spin->setValue(current);
        spin->setKeyboardTracking(false);
        auto *hexEdit = new FluentQt::LineEdit(container);
        hexEdit->setObjectName(QStringLiteral("industrialByteHexEdit"));
        hexEdit->setMaximumWidth(86);
        hexEdit->setText(formatHexBadge(current, caps.bitWidth));
        row->addWidget(spin, 1);
        row->addWidget(hexEdit);
        outer->addLayout(row);

        FluentQt::ComboBox *preset = nullptr;
        if (sevenSeg) {
            preset = new FluentQt::ComboBox(container);
            preset->setObjectName(QStringLiteral("industrialSevenSegPresetCombo"));
            preset->addItem(tr("自定义段码"), {}, -1);
            for (int d = 0; d < 16; ++d) {
                const int pat = sevenSegmentPatternForDigit(d);
                preset->addItem(tr("数字 %1 (%2)").arg(QString::number(d, 16).toUpper(), formatHexBadge(pat, 8)), {},
                                pat);
            }
            preset->addItem(tr("全灭 (0x00)"), {}, 0x00);
            preset->addItem(tr("全亮 (0xFF)"), {}, 0xFF);
            const int found = preset->findData(current);
            preset->setCurrentIndex(found >= 0 ? found : 0);
            outer->addWidget(preset);
        }

        const auto syncUi = [spin, hexEdit, preset, bw = caps.bitWidth](int v) {
            {
                const QSignalBlocker b(spin);
                spin->setValue(v);
            }
            {
                const QSignalBlocker b(hexEdit);
                hexEdit->setText(formatHexBadge(v, bw));
            }
            if (preset) {
                const QSignalBlocker b(preset);
                const int idx = preset->findData(v);
                preset->setCurrentIndex(idx >= 0 ? idx : 0);
            }
        };

        QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), container, [syncUi, commit](int v) {
            syncUi(v);
            commit(v);
        });
        QObject::connect(hexEdit, &QLineEdit::editingFinished, container,
                         [hexEdit, spin, maxVal = caps.sampleMaximum, syncUi, commit] {
                             QString text = hexEdit->text().trimmed();
                             if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
                                 text = text.mid(2);
                             bool ok = false;
                             const int parsed = text.toInt(&ok, 16);
                             if (ok && parsed >= 0 && parsed <= maxVal) {
                                 syncUi(parsed);
                                 commit(parsed);
                             } else {
                                 syncUi(spin->value());
                             }
                         });
        if (preset) {
            QObject::connect(preset, &FluentQt::ComboBox::currentIndexChanged, container, [preset, syncUi, commit](int) {
                const int v = preset->currentData().toInt();
                if (v >= 0) {
                    syncUi(v);
                    commit(v);
                }
            });
        }
        return container;
    }

    return nullptr;
}

std::optional<QJsonArray> editIndustrialStateMap(const QString &typeName, const IndustrialCapabilities &caps,
                                                 const QJsonObject &properties, const QJsonObject &enumTables,
                                                 QWidget *parent)
{
    StateMapDialog dialog(typeName, caps, properties, enumTables, parent);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return dialog.currentRules();
}

std::optional<QJsonArray> editBmsCellPoints(const QJsonArray &currentPoints, const QJsonObject &logic, QWidget *parent)
{
    BmsCellPointsDialog dialog(currentPoints, logic, parent);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return dialog.selectedPoints();
}

} // namespace fhmi
