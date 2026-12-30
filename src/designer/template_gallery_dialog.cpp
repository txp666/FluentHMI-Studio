#include "designer/template_gallery_dialog.h"

#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLayout>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace fhmi {

namespace {

bool isDarkMode()
{
    return FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;
}

// Compact wrapping layout for protocol/feature pills inside a template card.
class PillFlowLayout : public QLayout
{
  public:
    explicit PillFlowLayout(QWidget *parent = nullptr, int hSpacing = 6, int vSpacing = 5)
        : QLayout(parent), m_hSpacing(hSpacing), m_vSpacing(vSpacing)
    {
        setContentsMargins(0, 0, 0, 0);
    }

    ~PillFlowLayout() override
    {
        while (QLayoutItem *item = takeAt(0)) {
            delete item;
        }
    }

    void addItem(QLayoutItem *item) override { m_items.append(item); }
    int count() const override { return static_cast<int>(m_items.size()); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem *takeAt(int index) override
    {
        return (index >= 0 && index < m_items.size()) ? m_items.takeAt(index) : nullptr;
    }

    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }

    void setGeometry(const QRect &rect) override
    {
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }

    QSize sizeHint() const override { return minimumSize(); }

    QSize minimumSize() const override
    {
        QSize size;
        for (const QLayoutItem *item : m_items) {
            size = size.expandedTo(item->minimumSize());
        }
        const QMargins m = contentsMargins();
        return size + QSize(m.left() + m.right(), m.top() + m.bottom());
    }

  private:
    int doLayout(const QRect &rect, bool testOnly) const
    {
        const QMargins m = contentsMargins();
        const QRect effective = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
        int x = effective.x();
        int y = effective.y();
        int lineHeight = 0;

        for (QLayoutItem *item : m_items) {
            const QSize hint = item->sizeHint();
            int nextX = x + hint.width() + m_hSpacing;
            if (nextX - m_hSpacing > effective.right() && lineHeight > 0) {
                x = effective.x();
                y += lineHeight + m_vSpacing;
                nextX = x + hint.width() + m_hSpacing;
                lineHeight = 0;
            }
            if (!testOnly) {
                item->setGeometry(QRect(QPoint(x, y), hint));
            }
            x = nextX;
            lineHeight = std::max(lineHeight, hint.height());
        }
        return y + lineHeight - rect.y() + m.bottom();
    }

    QList<QLayoutItem *> m_items;
    int m_hSpacing = 6;
    int m_vSpacing = 5;
};

class PillBadge : public QWidget
{
  public:
    enum class Tone
    {
        Neutral,
        Accent,
        Warning,
    };

    PillBadge(const QString &text, Tone tone, QWidget *parent = nullptr) : QWidget(parent), m_text(text), m_tone(tone)
    {
        QFont f = font();
        f.setPointSizeF(std::max(9.0, f.pointSizeF() - 1.5));
        if (tone == Tone::Accent) {
            f.setWeight(QFont::DemiBold);
        }
        setFont(f);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override
    {
        const QFontMetrics fm(font());
        return QSize(fm.horizontalAdvance(m_text) + 12, fm.height() + 4);
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const bool dark = isDarkMode();
        const QColor accent = FluentQt::ThemeManager::instance()->accentColor();
        QColor bg;
        QColor fg;
        QColor border;
        switch (m_tone) {
        case Tone::Accent:
            bg = accent;
            bg.setAlpha(dark ? 54 : 30);
            fg = dark ? accent.lighter(135) : accent.darker(120);
            border = accent;
            border.setAlpha(dark ? 110 : 70);
            break;
        case Tone::Warning:
            bg = dark ? QColor(196, 43, 28, 56) : QColor(196, 43, 28, 24);
            fg = dark ? QColor(0xFF, 0x99, 0xA4) : QColor(0xC4, 0x2B, 0x1C);
            border = fg;
            border.setAlpha(80);
            break;
        case Tone::Neutral:
        default:
            bg = dark ? QColor(255, 255, 255, 18) : QColor(0, 0, 0, 12);
            fg = dark ? QColor(225, 225, 225) : QColor(58, 58, 58);
            border = dark ? QColor(255, 255, 255, 28) : QColor(0, 0, 0, 22);
            break;
        }

        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath path;
        path.addRoundedRect(r, r.height() / 2.0, r.height() / 2.0);
        painter.fillPath(path, bg);
        painter.setPen(QPen(border, 1.0));
        painter.drawPath(path);

        painter.setPen(fg);
        painter.setFont(font());
        painter.drawText(rect(), Qt::AlignCenter, m_text);
    }

  private:
    QString m_text;
    Tone m_tone = Tone::Neutral;
};

class TemplateCard : public FluentQt::CardWidget
{
  public:
    TemplateCard(int index, const TemplateGalleryDialog::TemplateEntry &entry, bool available,
                 std::function<void(int)> onSelect, std::function<void(int)> onActivate, QWidget *parent = nullptr)
        : FluentQt::CardWidget(parent), m_index(index), m_available(available), m_onSelect(std::move(onSelect)),
          m_onActivate(std::move(onActivate))
    {
        setObjectName(QStringLiteral("templateCard_%1").arg(entry.id));
        setBorderRadius(8);
        setClickEnabled(available);
        setCursor(available ? Qt::PointingHandCursor : Qt::ArrowCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 12, 14, 12);
        layout->setSpacing(6);

        auto *headerRow = new QHBoxLayout;
        headerRow->setContentsMargins(0, 0, 0, 0);
        headerRow->setSpacing(6);
        if (!entry.category.isEmpty()) {
            headerRow->addWidget(
                new PillBadge(entry.category, entry.featured ? PillBadge::Tone::Accent : PillBadge::Tone::Neutral, this));
        }
        if (entry.featured) {
            headerRow->addWidget(new PillBadge(QCoreApplication::translate("fhmi", "推荐"), PillBadge::Tone::Accent, this));
        }
        headerRow->addStretch(1);
        if (!available) {
            headerRow->addWidget(
                new PillBadge(QCoreApplication::translate("fhmi", "文件缺失"), PillBadge::Tone::Warning, this));
        }
        layout->addLayout(headerRow);

        auto *title = new FluentQt::StrongBodyLabel(entry.title, this);
        title->setWordWrap(true);
        layout->addWidget(title);

        auto *desc = new FluentQt::CaptionLabel(entry.description, this);
        desc->setWordWrap(true);
        desc->setTextColor(QColor(0x5C, 0x5C, 0x5C), QColor(0xB8, 0xB8, 0xB8));
        layout->addWidget(desc);

        if (!entry.tags.isEmpty()) {
            auto *pills = new PillFlowLayout(nullptr, 5, 4);
            for (const QString &tag : entry.tags) {
                pills->addWidget(new PillBadge(tag, PillBadge::Tone::Neutral, this));
            }
            layout->addLayout(pills);
        }
        layout->addStretch(1);

        if (!available) {
            const QString missingLabel =
                entry.filePath.isEmpty() ? (entry.id + QStringLiteral(".uidp")) : QDir::toNativeSeparators(entry.filePath);
            setToolTip(QCoreApplication::translate("fhmi", "未找到模板文件：%1").arg(missingLabel));
        } else {
            setToolTip(QDir::toNativeSeparators(entry.filePath));
        }
    }

    bool isAvailable() const { return m_available; }

    bool isCardSelected() const { return m_cardSelected; }

    void setCardSelected(bool selected)
    {
        if (m_cardSelected == selected) {
            return;
        }
        m_cardSelected = selected;
        update();
    }

  protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        FluentQt::CardWidget::mousePressEvent(event);
        if (m_available && event && event->button() == Qt::LeftButton && m_onSelect) {
            m_onSelect(m_index);
        }
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        FluentQt::CardWidget::mouseDoubleClickEvent(event);
        if (m_available && event && event->button() == Qt::LeftButton && m_onActivate) {
            m_onActivate(m_index);
        }
    }

    void paintEvent(QPaintEvent *event) override
    {
        FluentQt::CardWidget::paintEvent(event);
        if (!m_cardSelected) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor accent = FluentQt::ThemeManager::instance()->accentColor();
        const QColor tint(accent.red(), accent.green(), accent.blue(), isDarkMode() ? 28 : 16);
        const QRectF r = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
        painter.setBrush(tint);
        painter.setPen(QPen(accent, 2.0));
        painter.drawRoundedRect(r, borderRadius(), borderRadius());
    }

  private:
    int m_index = -1;
    bool m_available = false;
    bool m_cardSelected = false;
    std::function<void(int)> m_onSelect;
    std::function<void(int)> m_onActivate;
};

bool hasExamplesMarker(const QString &dirPath)
{
    if (dirPath.isEmpty()) {
        return false;
    }
    const QDir dir(dirPath);
    if (!dir.exists()) {
        return false;
    }
    return QFileInfo::exists(dir.filePath(QStringLiteral("demo.uidp"))) ||
           QFileInfo::exists(dir.filePath(QStringLiteral("ate-eol-workstation-demo.uidp"))) ||
           QFileInfo::exists(dir.filePath(QStringLiteral("bms-ate-aging-bench.uidp")));
}

} // namespace

TemplateGalleryDialog::TemplateGalleryDialog(const QList<TemplateEntry> &entries, QWidget *parent)
    : AppDialog(tr("行业标杆模板库"), parent), m_entries(entries)
{
    setObjectName(QStringLiteral("templateGalleryDialog"));
    setPreferredSize(QSize(840, 620));

    auto *intro =
        new FluentQt::CaptionLabel(tr("选择一套行业标杆工程作为起点，模板将以未保存副本打开，不会修改内置示例文件。"), widget());
    intro->setWordWrap(true);
    intro->setTextColor(QColor(0x5C, 0x5C, 0x5C), QColor(0xB8, 0xB8, 0xB8));
    viewLayout()->addWidget(intro);

    auto *scroll = new FluentQt::ScrollArea(widget());
    scroll->setObjectName(QStringLiteral("templateGalleryScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->enableTransparentBackground();

    auto *gridHost = new QWidget(scroll);
    gridHost->setAttribute(Qt::WA_TranslucentBackground);
    auto *grid = new QGridLayout(gridHost);
    grid->setContentsMargins(2, 2, 8, 2);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(10);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);

    int firstAvailable = -1;
    for (int i = 0; i < m_entries.size(); ++i) {
        const TemplateEntry &entry = m_entries.at(i);
        const bool available = !entry.filePath.isEmpty() && QFileInfo(entry.filePath).isFile();
        if (available && firstAvailable < 0) {
            firstAvailable = i;
        }
        auto *card = new TemplateCard(
            i, entry, available, [this](int idx) { selectIndex(idx); },
            [this](int idx) {
                selectIndex(idx);
                if (m_selectedIndex == idx) {
                    yesButton()->click();
                }
            },
            gridHost);
        grid->addWidget(card, i / 2, i % 2);
        m_cards.append(card);
    }
    grid->setRowStretch((m_entries.size() + 1) / 2, 1);

    scroll->setWidget(gridHost);
    viewLayout()->addWidget(scroll, 1);

    m_statusLabel = new FluentQt::CaptionLabel(widget());
    m_statusLabel->setObjectName(QStringLiteral("templateGalleryStatusLabel"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4));
    m_statusLabel->hide();
    viewLayout()->addWidget(m_statusLabel);

    yesButton()->setText(tr("以此模板新建工程"));
    yesButton()->setMinimumHeight(32);
    cancelButton()->setMinimumHeight(32);
    selectIndex(firstAvailable);

    setValidator([this]() {
        const QString path = selectedTemplatePath();
        if (path.isEmpty() || !QFileInfo(path).isFile()) {
            m_statusLabel->setText(tr("请选择一个可用的工程模板"));
            m_statusLabel->show();
            return false;
        }
        m_statusLabel->hide();
        return true;
    });
}

QString TemplateGalleryDialog::selectedTemplatePath() const
{
    if (m_selectedIndex < 0 || m_selectedIndex >= m_entries.size()) {
        return {};
    }
    return m_entries.at(m_selectedIndex).filePath;
}

void TemplateGalleryDialog::selectIndex(int index)
{
    m_selectedIndex = -1;
    for (int i = 0; i < m_cards.size(); ++i) {
        auto *card = static_cast<TemplateCard *>(m_cards.at(i));
        const bool selected = (i == index) && card->isAvailable();
        card->setCardSelected(selected);
        if (selected) {
            m_selectedIndex = i;
        }
    }
    yesButton()->setEnabled(m_selectedIndex >= 0);
    if (m_selectedIndex >= 0 && m_statusLabel) {
        m_statusLabel->hide();
    }
}

QString TemplateGalleryDialog::findExamplesRoot()
{
    QStringList candidates;
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        candidates.append(QDir(appDir).filePath(QStringLiteral("examples")));
        candidates.append(QDir(appDir).absoluteFilePath(QStringLiteral("../Resources/examples")));
        candidates.append(QStringLiteral("/usr/share/fluenthmi-studio/examples"));

        // Walk up dev build tree (e.g. build/FluentHMIStudio.app/Contents/MacOS -> repo root).
        QDir probe(appDir);
        for (int depth = 1; depth <= 5; ++depth) {
            if (!probe.cdUp()) {
                break;
            }
            candidates.append(probe.filePath(QStringLiteral("examples")));
        }
    }
#ifdef FHMI_SOURCE_DIR
    candidates.append(QDir(QStringLiteral(FHMI_SOURCE_DIR)).filePath(QStringLiteral("examples")));
#endif
    for (const QString &candidate : std::as_const(candidates)) {
        const QString clean = QDir::cleanPath(candidate);
        if (hasExamplesMarker(clean)) {
            return clean;
        }
    }
    for (const QString &candidate : std::as_const(candidates)) {
        const QString clean = QDir::cleanPath(candidate);
        if (QFileInfo(clean).isDir()) {
            return clean;
        }
    }
    return {};
}

QList<TemplateGalleryDialog::TemplateEntry> TemplateGalleryDialog::defaultTemplates(const QString &examplesRoot)
{
    const QString root = examplesRoot.isEmpty() ? findExamplesRoot() : examplesRoot;
    const auto resolve = [&root](const QString &fileName) {
        return root.isEmpty() ? QString() : QDir(root).filePath(fileName);
    };

    return {
        {
            QStringLiteral("bms-ate-aging-bench"),
            tr("新能源 BMS / 程控电源 72h 老化测试台"),
            tr("新能源 / BMS 老化"),
            tr("集成电芯矩阵监控、CAN FD 报文解析、SCPI 程控电源与 72 小时循环老化测试序列，适用于动力电池包耐久验证。"),
            {QStringLiteral("CAN FD"), QStringLiteral("SCPI"), QStringLiteral("Timer 72h"),
             QStringLiteral("TestSequencer"), QStringLiteral("BmsCellMatrix")},
            resolve(QStringLiteral("bms-ate-aging-bench.uidp")),
            true,
        },
        {
            QStringLiteral("servo-drive-commissioning-bench"),
            tr("电驱与伺服参数整定联调台"),
            tr("电驱 / 伺服联调"),
            tr("面向电驱与伺服系统 PID 整定联调，联动三菱 MC 与 EtherCAT CoE 插件，提供 X-Y 轨迹分析与故障录波。"),
            {tr("三菱 MC"), tr("EtherCAT CoE 插件"), tr("X-Y 轨迹"), QStringLiteral("FaultRecorder")},
            resolve(QStringLiteral("servo-drive-commissioning-bench.uidp")),
            true,
        },
        {
            QStringLiteral("plc-vision-eol-station"),
            tr("PLC + 机器视觉 + 扫码 EOL 终检站"),
            tr("产线 / EOL 终检"),
            tr("结合西门子 S7 PLC、OPC UA 产线数据、工业视觉检测与扫码序列步进，适用于离散制造下线全检工位。"),
            {QStringLiteral("S7 PLC"), QStringLiteral("OPC UA"), QStringLiteral("VisionView"),
             QStringLiteral("TestSequencer"), QStringLiteral("Timer")},
            resolve(QStringLiteral("plc-vision-eol-station.uidp")),
            true,
        },
        {
            QStringLiteral("ate-eol-workstation-demo"),
            tr("ATE 伺服执行器 EOL 终检工位"),
            tr("自动化测试 / ATE"),
            tr("基于倍福 ADS、EtherCAT 协议插件与 SCPI 仪器的伺服执行器终检工位，支持视觉复核与标准测试步序。"),
            {QStringLiteral("Beckhoff ADS"), tr("EtherCAT 插件"), QStringLiteral("SCPI"),
             QStringLiteral("VisionView")},
            resolve(QStringLiteral("ate-eol-workstation-demo.uidp")),
            false,
        },
        {
            QStringLiteral("smart-lab-station-demo"),
            tr("智能实验工位（MC 3E + SCPI + 插件）"),
            tr("实验室 / 多协议联调"),
            tr("综合演示三菱 MC 3E PLC、SCPI 仪表与自定义协议插件的协同数据采集、命令控制与多通道实时曲线。"),
            {tr("三菱 MC"), QStringLiteral("SCPI"), tr("协议插件")},
            resolve(QStringLiteral("smart-lab-station-demo.uidp")),
            false,
        },
        {
            QStringLiteral("vision-forensics-demo"),
            tr("AOI 视觉检测与 4D 故障取证工作站"),
            tr("视觉检测 / 故障取证"),
            tr("融合 AOI 工业视觉流检测、自定义 SVG 扩展控件包与 4D 故障录波回放，用于产线偶发故障快速定位。"),
            {QStringLiteral("VisionView"), tr("SVG 控件包"), tr("4D 故障取证")},
            resolve(QStringLiteral("vision-forensics-demo.uidp")),
            false,
        },
    };
}

} // namespace fhmi
