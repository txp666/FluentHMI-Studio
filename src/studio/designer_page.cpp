#include "studio/designer_page.h"
#include "core/value_text.h"
#include "core/binding.h"
#include "core/frame_templates.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "core/s7.h"
#include "core/sealed_project.h"
#include "core/sidecar_plugin.h"
#include "core/widget_pack.h"
#include "designer/canvas_item.h"
#include "designer/design_scene.h"
#include "designer/property_editor.h"
#include "designer/project_frame_templates.h"
#include "designer/sidecar_plugin_dialog.h"
#include "designer/widget_outline.h"
#include "designer/widget_palette.h"
#include "runtime/hmi_widget.h"
#include "runtime/ui_helpers.h"
#include "studio/ai_assistant_panel.h"
#include "studio/project_data_page.h"

#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CommandBar.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/SmoothScrollDelegate.h>

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMetaMethod>
#include <QtCore/QMimeData>
#include <QtCore/QSaveFile>
#include <QtCore/QScopeGuard>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QAction>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>
#include <QtGui/QIconEngine>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QShowEvent>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QAbstractSpinBox>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <functional>
#include <optional>

namespace fhmi {

namespace {

using FluentQt::FluentIcon;

// Ctrl/⌘ + wheel zooms; plain wheel and trackpad gestures scroll; the middle button drags the canvas.
class DesignView : public QGraphicsView
{
  public:
    using QGraphicsView::QGraphicsView;
    std::function<void(const QPoint &, const QPointF &)> onContextMenu;

  protected:
    // A middle press is taken here, before the scene sees it, so it never selects, moves, rubber-bands or reaches a
    // widget, whatever is under the pointer. The content follows the mouse 1:1 in screen pixels through the scroll
    // bars (the same ones the wheel moves); a canvas that fits has nothing to scroll and stays put.
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::MiddleButton) {
            // Not in the middle of a left drag: that drag would never see its release.
            if (!m_panning && event->buttons() == Qt::MiddleButton) {
                m_panning = true;
                m_panLast = event->position().toPoint();
                m_hadCursor = viewport()->testAttribute(Qt::WA_SetCursor);
                m_savedCursor = viewport()->cursor();
                viewport()->setCursor(Qt::ClosedHandCursor);
            }
            event->accept();
            return;
        }
        if (m_panning) { // another button while panning: ignore it
            event->accept();
            return;
        }
        QGraphicsView::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_panning) {
            if (!(event->buttons() & Qt::MiddleButton)) { // the release was lost
                endPan();
                return;
            }
            const QPoint pos = event->position().toPoint();
            const QPoint delta = pos - m_panLast;
            m_panLast = pos;
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
            verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
            event->accept();
            return;
        }
        QGraphicsView::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (m_panning) {
            if (event->button() == Qt::MiddleButton) {
                endPan();
            }
            event->accept();
            return;
        }
        QGraphicsView::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::MiddleButton || m_panning) {
            event->accept();
            return;
        }
        QGraphicsView::mouseDoubleClickEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        if (m_panning) {
            event->accept();
            return;
        }
        if (onContextMenu) {
            onContextMenu(event->globalPos(), mapToScene(event->pos()));
            event->accept();
            return;
        }
        QGraphicsView::contextMenuEvent(event);
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (event->modifiers() & Qt::ControlModifier) {
            const qreal factor = event->angleDelta().y() > 0 ? 1.1 : 1 / 1.1;
            const qreal next = transform().m11() * factor;
            if (next > 0.2 && next < 4) {
                scale(factor, factor);
            }
            event->accept();
            return;
        }
        QGraphicsView::wheelEvent(event);
    }

  private:
    void endPan()
    {
        m_panning = false;
        if (m_hadCursor) {
            viewport()->setCursor(m_savedCursor);
        } else {
            viewport()->unsetCursor();
        }
    }

    bool m_panning = false;
    bool m_hadCursor = false;
    QPoint m_panLast;
    QCursor m_savedCursor;
};

// 重做 is 撤销's arrow turned left to right, as Fluent has no redo icon. It paints through the Fluent icon, so it
// follows the theme as that does.
class MirroredIconEngine : public QIconEngine
{
  public:
    explicit MirroredIconEngine(const QIcon &icon) : m_icon(icon) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        painter->save();
        painter->translate(rect.left() + rect.right() + 1, 0);
        painter->scale(-1, 1);
        m_icon.paint(painter, rect, Qt::AlignCenter, mode, state);
        painter->restore();
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return QPixmap::fromImage(m_icon.pixmap(size, mode, state).toImage().flipped(Qt::Horizontal));
    }

    QIconEngine *clone() const override { return new MirroredIconEngine(m_icon); }

  private:
    QIcon m_icon;
};

// A new project: its app name is in the interface language (a file without one opens as 上位机).
Project blankProject()
{
    Project project;
    project.appName = DesignerPage::tr("上位机");
    return project;
}

QString projectFilter() { return QCoreApplication::translate("fhmi", "FluentHMI / PyQt UI Designer 工程 (*.uidp)"); }

constexpr int kHistoryLimit = 100;
constexpr int kMaxRecentProjects = 10;
const QString LastProjectDirKey = QStringLiteral("studio/lastProjectDir");
const QString RecentProjectsKey = QStringLiteral("studio/recentProjects");

QStringList loadRecentProjects()
{
    const QStringList stored = QSettings().value(RecentProjectsKey).toStringList();
    QStringList valid;
    for (const QString &path : stored) {
        const QString clean = QDir::cleanPath(path);
        if (!clean.isEmpty() && QFileInfo(clean).isFile() && !valid.contains(clean)) {
            valid.append(clean);
        }
    }
    if (valid != stored) {
        QSettings().setValue(RecentProjectsKey, valid);
    }
    return valid;
}

void rememberProjectPath(const QString &path)
{
    const QFileInfo info(path);
    const QString abs = QDir::cleanPath(info.absoluteFilePath());
    if (abs.isEmpty()) {
        return;
    }
    QSettings settings;
    settings.setValue(LastProjectDirKey, info.absolutePath());
    QStringList recent = loadRecentProjects();
    recent.removeAll(abs);
    recent.prepend(abs);
    while (recent.size() > kMaxRecentProjects) {
        recent.removeLast();
    }
    settings.setValue(RecentProjectsKey, recent);
}

// Copied widgets retain their source version. Plain snippets without a version are written for this editor.
std::optional<QJsonObject> clipboardDocument(const QByteArray &content, bool plainText)
{
    const QJsonDocument document = QJsonDocument::fromJson(content);
    const QJsonObject object = document.object();
    QJsonArray widgets;
    if (document.isObject() && object.value(QStringLiteral("widgets")).isArray()) {
        widgets = object.value(QStringLiteral("widgets")).toArray();
    } else if (plainText && document.isArray()) {
        widgets = document.array();
    } else if (plainText && document.isObject() && object.contains(QStringLiteral("type"))) {
        widgets = {object};
    } else {
        return std::nullopt;
    }
    QJsonObject selection{{QStringLiteral("widgets"), widgets}};
    const bool hasExplicitVersion = object.contains(QStringLiteral("version"));
    selection.insert(QStringLiteral("version"), hasExplicitVersion
                                                    ? object.value(QStringLiteral("version"))
                                                    : QJsonValue(Project::formatVersion(widgets, {}, {}, object.value(QStringLiteral("enumTables")).toObject())));
    if (object.contains(QStringLiteral("requiredFeatures"))) {
        selection.insert(QStringLiteral("requiredFeatures"), object.value(QStringLiteral("requiredFeatures")));
    } else if (!hasExplicitVersion) {
        const QStringList features = Project::requiredFeatures(widgets);
        if (!features.isEmpty()) {
            QJsonArray featureArray;
            for (const QString &feature : features) {
                featureArray.append(feature);
            }
            selection.insert(QStringLiteral("requiredFeatures"), featureArray);
        }
    }
    if (object.contains(QStringLiteral("frameTemplates")))
        selection.insert(QStringLiteral("frameTemplates"), object.value(QStringLiteral("frameTemplates")));
    if (object.contains(QStringLiteral("enumTables")))
        selection.insert(QStringLiteral("enumTables"), object.value(QStringLiteral("enumTables")));
    if (object.contains(QStringLiteral("assetBaseDir")))
        selection.insert(QStringLiteral("assetBaseDir"), object.value(QStringLiteral("assetBaseDir")));
    return selection;
}

QJsonObject referencedEnums(const QJsonObject &tables, const QJsonArray &widgets)
{
    QJsonObject used;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto name = widget.value(QStringLiteral("properties")).toObject().value(QStringLiteral("enumTable")).toString();
        if (tables.contains(name))
            used.insert(name, tables.value(name));
        return true;
    });
    return used;
}

// Bring each referenced table with the pasted widgets. A conflicting name in the destination keeps its meaning.
QJsonArray importEnumReferences(QJsonArray widgets, const QJsonObject &source, QJsonObject &destination)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets.at(i).toObject();
        auto props = widget.value(QStringLiteral("properties")).toObject();
        const auto original = props.value(QStringLiteral("enumTable")).toString();
        if (source.contains(original)) {
            const auto name = importEnumTable(original, source, destination);
            if (name != original) {
                props.insert(QStringLiteral("enumTable"), name);
                widget.insert(QStringLiteral("properties"), props);
            }
        }
        if (widget.contains(QStringLiteral("children")))
            widget.insert(QStringLiteral("children"), importEnumReferences(widget.value(QStringLiteral("children")).toArray(), source, destination));
        widgets[i] = widget;
    }
    return widgets;
}

QJsonObject referencedFrameTemplates(const QJsonObject &library, const QJsonArray &widgets)
{
    QJsonObject templates;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        auto ids = FrameTemplates::receiveIds(props);
        ids.append(FrameTemplates::sendIds(props));
        for (const auto &id : ids) {
            if (library.contains(id))
                templates.insert(id, library.value(id));
        }
        return true;
    });
    return templates;
}

QJsonArray copyTemplateReferences(const Project &project, QJsonArray widgets)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets.at(i).toObject();
        if (supportsRouteTransport(widget.value(QStringLiteral("type")).toString(), RouteTransport::Bytes)) {
            auto props = widget.value(QStringLiteral("properties")).toObject();
            // A copied card keeps the template it used, including one inherited from the source project.
            if (FrameTemplates::receiveIds(props).isEmpty()) {
                const auto id = project.linkReceiveTemplateId(props);
                if (!id.isEmpty()) {
                    props.insert(FrameTemplates::ReceiveId, id);
                    widget.insert(QStringLiteral("properties"), props);
                }
            }
        }
        if (widget.contains(QStringLiteral("children")))
            widget.insert(QStringLiteral("children"),
                          copyTemplateReferences(project, widget.value(QStringLiteral("children")).toArray()));
        widgets[i] = widget;
    }
    return widgets;
}

QString rebasedPath(const QString &path, const QDir &from, const QDir &to)
{
    return path.isEmpty() || !QDir::isRelativePath(path) ? path : to.relativeFilePath(from.absoluteFilePath(path));
}

QJsonObject rebasedAssetProperties(const QString &type, QJsonObject props, const QDir &from, const QDir &to)
{
    const auto rebase = [&](QJsonObject &object, const QString &key) {
        const auto path = object.value(key).toString();
        if (!path.isEmpty() && QDir::isRelativePath(path))
            object.insert(key, rebasedPath(path, from, to));
    };
    if (type == u"ImageDisplay")
        rebase(props, QStringLiteral("imagePath"));
    if (type == u"VisionView") {
        const QString mode = props.value(QStringLiteral("sourceMode"))
                                 .toString(QStringLiteral("本地图像/测试源")) // i18n: value
                                 .trimmed();
        const QString url = props.value(QStringLiteral("sourceUrl")).toString().trimmed();
        if (mode == QStringLiteral("本地图像/测试源") && !url.isEmpty() && // i18n: value
            url.compare(QStringLiteral("sim://inspection"), Qt::CaseInsensitive) != 0 && QDir::isRelativePath(url)) {
            props.insert(QStringLiteral("sourceUrl"), rebasedPath(url, from, to));
        }
    }
    const bool can = type == u"CanConfigCard";
    if (!can && !supportsRouteTransport(type, RouteTransport::Modbus))
        return props;
    const auto file = can ? QStringLiteral("dbcFile") : QStringLiteral("modbusMapFile");
    rebase(props, file);
    if (can || type == u"TcpConfigCard") {
        const auto key = can ? QStringLiteral("canChannels") : QStringLiteral("tcpTargets");
        auto rows = props.value(key).toArray();
        for (qsizetype i = 0; i < rows.size(); ++i) {
            auto row = rows.at(i).toObject();
            rebase(row, file);
            rows[i] = row;
        }
        if (!rows.isEmpty())
            props.insert(key, rows);
    }
    return props;
}

QJsonArray rebasedAssets(QJsonArray widgets, const QDir &from, const QDir &to)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets.at(i).toObject();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const auto updated = rebasedAssetProperties(widget.value("type").toString(), props, from, to);
        if (updated != props)
            widget.insert(QStringLiteral("properties"), updated);
        if (widget.contains(QStringLiteral("children"))) {
            widget.insert(QStringLiteral("children"),
                          rebasedAssets(widget.value(QStringLiteral("children")).toArray(), from, to));
        }
        widgets[i] = widget;
    }
    return widgets;
}

} // namespace

DesignerPage::DesignerPage(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("designerPage"));
    m_recoveryDebounce.setSingleShot(true);
    m_recoveryMaxWait.setSingleShot(true);
    connect(&m_recoveryDebounce, &QTimer::timeout, this, &DesignerPage::flushRecoverySnapshot);
    connect(&m_recoveryMaxWait, &QTimer::timeout, this, &DesignerPage::flushRecoverySnapshot);
    buildUi();
    load(blankProject());
}

DesignerPage::~DesignerPage()
{
    qApp->removeEventFilter(this);
    // QWidget clears child focus after the edit history members have been destroyed.
    disconnect(qApp, nullptr, this, nullptr);
    if (m_standaloneData) {
        m_standaloneData->shutdown();
        delete m_standaloneData.data();
    }
}

void DesignerPage::buildUi()
{
    m_scene = new DesignScene(this);
    m_palette = new WidgetPalette(this);
    m_outline = new WidgetOutline(this);
    m_outline->setScene(m_scene);
    m_properties = new PropertyEditor(this);
    m_properties->setScene(m_scene);
    m_properties->setRouteEdits({[this] { return snapshot(); },
        [this](const ProjectEdits::Mutation &edit, const QString &key) { applyProjectEdit(edit, key); }});
    m_aiAssistant = new AiAssistantPanel(this);
    m_aiAssistant->setProjectProvider([this]() { return snapshot(); });

    auto *rightPanel = new QWidget(this);
    rightPanel->setObjectName(QStringLiteral("designerRightPanel"));
    auto *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(0, 6, 0, 0);
    rightLayout->setSpacing(4);
    auto *rightTabs = new FluentQt::SegmentedWidget(rightPanel);
    rightTabs->setObjectName(QStringLiteral("rightPanelTabs"));
    rightTabs->addItem(QStringLiteral("properties"), tr("属性"));
    rightTabs->addItem(QStringLiteral("ai"), tr("AI 助手"));
    rightTabs->setCurrentItem(QStringLiteral("properties"));
    auto *rightStack = new QStackedWidget(rightPanel);
    rightStack->addWidget(m_properties);
    rightStack->addWidget(m_aiAssistant);
    connect(rightTabs, &FluentQt::SegmentedWidget::currentItemChanged, rightStack, [rightStack](const QString &key) {
        rightStack->setCurrentIndex(key == QLatin1String("ai") ? 1 : 0);
    });
    auto *rightTabsRow = new QHBoxLayout;
    rightTabsRow->setContentsMargins(4, 0, 8, 0);
    rightTabsRow->addWidget(rightTabs);
    rightLayout->addLayout(rightTabsRow);
    rightLayout->addWidget(rightStack, 1);

    auto *leftPanel = new QWidget(this);
    leftPanel->setObjectName(QStringLiteral("designerLeftPanel"));
    auto *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 6, 0, 0);
    leftLayout->setSpacing(4);
    auto *leftTabs = new FluentQt::SegmentedWidget(leftPanel);
    leftTabs->setObjectName(QStringLiteral("leftPanelTabs"));
    leftTabs->addItem(QStringLiteral("palette"), tr("控件库"));
    leftTabs->addItem(QStringLiteral("outline"), tr("层级"));
    leftTabs->setCurrentItem(QStringLiteral("palette"));
    auto *leftStack = new QStackedWidget(leftPanel);
    leftStack->addWidget(m_palette);
    leftStack->addWidget(m_outline);
    connect(leftTabs, &FluentQt::SegmentedWidget::currentItemChanged, leftStack, [leftStack](const QString &key) {
        leftStack->setCurrentIndex(key == QLatin1String("outline") ? 1 : 0);
    });
    auto *tabsRow = new QHBoxLayout;
    tabsRow->setContentsMargins(8, 0, 4, 0);
    tabsRow->addWidget(leftTabs);
    leftLayout->addLayout(tabsRow);
    leftLayout->addWidget(leftStack, 1);

    auto *designView = new DesignView(m_scene, this);
    m_view = designView;
    m_view->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    m_view->setDragMode(QGraphicsView::RubberBandDrag);
    m_view->setAlignment(Qt::AlignCenter);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setAcceptDrops(true);
    m_view->setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
    // Fluent overlay scroll bars instead of the platform ones; Ctrl+wheel still zooms.
    new FluentQt::SmoothScrollDelegate(m_view);
    designView->onContextMenu = [this](const QPoint &globalPos, const QPointF &scenePos) {
        CanvasItem *hit = nullptr;
        for (QGraphicsItem *item : m_scene->items(scenePos)) {
            if (item->type() == CanvasItem::Type && item->isVisible()) {
                hit = static_cast<CanvasItem *>(item);
                break;
            }
        }
        if (hit && !hit->isSelected()) {
            m_scene->clearSelection();
            hit->setSelected(true);
        }
        showItemContextMenu(hit, globalPos);
    };

    // The same buttons in the same order as PyQt UI Designer's; icons only, the tooltip names each and its keys.
    auto *bar = new FluentQt::CommandBar(this);
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    bar->setButtonTight(true);
    const auto action = [this, bar](FluentIcon icon, const QString &text, const QKeySequence &shortcut,
                                    const std::function<void()> &slot) {
        QAction *a = bar->addAction(icon, text);
        a->setToolTip(shortcut.isEmpty() ? text
                                         : QStringLiteral("%1 (%2)").arg(text, shortcut.toString(QKeySequence::NativeText)));
        if (!shortcut.isEmpty()) {
            a->setShortcut(shortcut);
            a->setShortcutContext(Qt::WindowShortcut);
            addAction(a);
        }
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    // The side panels' switches sit at the two ends of the bar; the canvas takes a hidden panel's room.
    const auto panelSwitch = [this, bar](QWidget *panel, const QString &title, const QString &icon) {
        QAction *a = bar->addAction(widgetIcon(icon + QStringLiteral("_on")), tr("隐藏%1").arg(title));
        a->setToolTip(a->text());
        connect(a, &QAction::triggered, this, [a, panel, title, icon]() {
            const bool shown = panel->isHidden();
            panel->setVisible(shown);
            a->setIcon(widgetIcon(shown ? icon + QStringLiteral("_on") : icon));
            a->setText((shown ? DesignerPage::tr("隐藏%1") : DesignerPage::tr("显示%1")).arg(title));
            a->setToolTip(a->text());
        });
    };
    panelSwitch(leftPanel, tr("控件库"), QStringLiteral("panel_left"));
    bar->addSeparator();
    action(FluentIcon::Add, tr("新建"), QKeySequence::New, [this]() { newProject(); });
    action(FluentIcon::Folder, tr("打开"), QKeySequence::Open, [this]() { openProject(); });
    m_saveAction = action(FluentIcon::Save, tr("保存"), QKeySequence::Save, [this]() { save(); });
    action(FluentIcon::SaveAs, tr("另存为"), QKeySequence::SaveAs, [this]() { saveAs(); });
    auto *templatesBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentIcon::BookShelf), tr("行业模板"), bar);
    templatesBtn->setObjectName(QStringLiteral("designerTemplatesButton"));
    fluentToolTip(
        templatesBtn,
        tr("浏览并从 6 套行业标杆模板新建工程副本 (%1)")
            .arg(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N).toString(QKeySequence::NativeText)));
    connect(templatesBtn, &QPushButton::clicked, this, &DesignerPage::templateGalleryRequested);
    bar->addWidget(templatesBtn);
    auto *logic = new FluentQt::TransparentPushButton(tr("数据与报警"), bar);
    logic->setObjectName(QStringLiteral("projectLogicButton"));
    fluentToolTip(logic, tr("管理工程数据点、防抖报警、帧格式模板、自动测试序列与联动规则"));
    connect(logic, &QPushButton::clicked, m_properties, &PropertyEditor::editProjectLogic);
    bar->addWidget(logic);
    bar->addSeparator();
    // Copy and paste retain their normal text-field behavior.
    m_undoAction = action(FluentIcon::Cancel, tr("撤销"), QKeySequence::Undo, [this]() { undo(); });
    m_redoAction = action(FluentIcon::Cancel, tr("重做"), QKeySequence::Redo, [this]() { redo(); });
    m_redoAction->setIcon(QIcon(new MirroredIconEngine(m_redoAction->icon())));
    auto redoKeys = QKeySequence::keyBindings(QKeySequence::Redo);
    for (const auto &key : {QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)})
        if (!redoKeys.contains(key)) redoKeys.append(key);
    m_redoAction->setShortcuts(redoKeys);
    m_saveAction->setObjectName("projectSave");
    m_redoAction->setObjectName("projectRedo");
    m_undoAction->setObjectName("projectUndo");
    qApp->installEventFilter(this);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *old, QWidget *) {
        if (old && (qobject_cast<QLineEdit *>(old) || qobject_cast<QAbstractSpinBox *>(old)))
            endEditSequence();
    });
    connect(this, &DesignerPage::projectChanged, this, &DesignerPage::projectRevised);
    connect(m_properties, &PropertyEditor::workspaceRequested, this, [this](const QString &tab, const QString &key) {
        if (isSignalConnected(QMetaMethod::fromSignal(&DesignerPage::workspaceRequested))) {
            emit workspaceRequested(tab, key);
            return;
        }
        if (!m_standaloneData) {
            m_standaloneData = new ProjectDataPage(this, this);
            m_standaloneData->setWindowFlag(Qt::Window);
            m_standaloneData->setWindowTitle(tr("工程数据"));
            m_standaloneData->resize(1100, 700);
            connect(m_standaloneData, &ProjectDataPage::showDataRequested, m_standaloneData, [this] {
                m_standaloneData->show();
                m_standaloneData->raise();
                requestWindowActivation(m_standaloneData);
            });
            connect(m_standaloneData, &ProjectDataPage::showDesignRequested, m_standaloneData, &QWidget::hide);
        }
        m_standaloneData->open(tab, key);
    });
    bar->addSeparator();
    m_copyAction = action(FluentIcon::Copy, tr("复制"), QKeySequence::Copy, [this]() { copy(); });
    action(FluentIcon::Paste, tr("粘贴"), QKeySequence::Paste, [this]() { paste(); });
    action(FluentIcon::Delete, tr("删除"), QKeySequence(), [this]() { m_scene->deleteSelected(); });
    bar->addSeparator();
    const auto aligner = [this](Alignment alignment) { return [this, alignment]() { m_scene->align(alignment); }; };
    auto *menu = new FluentQt::RoundMenu(this);
    const QList<QPair<QString, Alignment>> alignments = {
        {tr("左对齐"), Alignment::Left},
        {tr("右对齐"), Alignment::Right},
        {tr("顶对齐"), Alignment::Top},
        {tr("底对齐"), Alignment::Bottom},
        {tr("水平居中"), Alignment::HorizontalCenter},
        {tr("垂直居中"), Alignment::VerticalCenter},
        {tr("横向等距分布"), Alignment::DistributeHorizontally},
        {tr("纵向等距分布"), Alignment::DistributeVertically},
    };
    for (const auto &entry : alignments) {
        connect(menu->addAction(entry.first), &QAction::triggered, this, aligner(entry.second));
    }
    action(FluentIcon::Alignment, tr("对齐"), QKeySequence(), [menu]() { menu->exec(QCursor::pos(), true); });
    bar->addSeparator();
    QAction *grid = action(FluentIcon::Tiles, tr("网格"), QKeySequence(), []() {});
    grid->setCheckable(true);
    grid->setChecked(true);
    connect(grid, &QAction::toggled, m_scene, &DesignScene::setGridVisible);
    action(FluentIcon::ZoomIn, tr("放大"), QKeySequence::ZoomIn, [this]() { zoomBy(1.15); });
    action(FluentIcon::ZoomOut, tr("缩小"), QKeySequence::ZoomOut, [this]() { zoomBy(1 / 1.15); });
    action(FluentIcon::FitPage, tr("适应窗口"), QKeySequence(Qt::CTRL | Qt::Key_0), [this]() { fitCanvas(); });
    action(FluentIcon::Zoom, tr("实际大小"), QKeySequence(), [this]() { m_view->resetTransform(); });
    bar->addSeparator();
    panelSwitch(rightPanel, tr("属性"), QStringLiteral("panel_right"));

    auto *center = new QWidget(this);
    auto *centerLayout = new QVBoxLayout(center);
    centerLayout->setContentsMargins(0, 4, 0, 0);
    centerLayout->setSpacing(4);
    centerLayout->addWidget(bar);
    centerLayout->addWidget(m_view, 1);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(leftPanel);
    splitter->addWidget(center);
    splitter->addWidget(rightPanel);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({216, 754, 330});
    splitter->setChildrenCollapsible(false);
    leftPanel->setMinimumWidth(180);
    rightPanel->setMinimumWidth(280);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 0, 8, 8);
    layout->addWidget(splitter);

    connect(m_palette, &WidgetPalette::widgetActivated, this, [this](const QString &type) {
        const QPointF center = m_view->mapToScene(m_view->viewport()->rect().center());
        const QPointF page(std::clamp<qreal>(center.x(), 0, m_project.canvasWidth - 40),
                           std::clamp<qreal>(center.y(), 0, m_project.canvasHeight - 40));
        m_scene->createItem(type, page);
    });
    connect(m_palette, &WidgetPalette::managePluginsRequested, this, &DesignerPage::openSidecarPluginManager);
    connect(m_scene, &QGraphicsScene::selectionChanged, this, [this]() {
        const QList<CanvasItem *> selected = m_scene->selectedCanvasItems();
        m_properties->showItem(selected.size() == 1 ? selected.first() : nullptr);
        m_aiAssistant->setSelectedItems(selected);
        m_outline->syncSelection();
        updateEditActions();
    });
    connect(m_aiAssistant, &AiAssistantPanel::applyProjectRequested, this, &DesignerPage::applyAiProject);
    connect(m_aiAssistant, &AiAssistantPanel::notify, this, &DesignerPage::notify);
    connect(m_outline, &WidgetOutline::itemContextMenuRequested, this, &DesignerPage::showItemContextMenu);
    connect(m_scene, &DesignScene::itemPropertiesChanged, this, [this](CanvasItem *item) {
        if (m_properties->currentItem() == item) {
            m_properties->refreshGeometry();
        }
    });
    connect(m_scene, &DesignScene::editorPageChanged, this, [this](CanvasItem *item) {
        m_history[m_historyIndex].editorPages.insert(item->widgetId(), item->editorPage());
    });
    connect(m_scene, &DesignScene::connectionRenamed, this, [this](const QString &previous, const QString &current) {
        renameAutomationWidget(m_project.logic, previous, current);
        if (m_project.recentEndpoints.contains(previous))
            m_project.recentEndpoints.insert(current, m_project.recentEndpoints.take(previous));
        if (m_project.recentTextSamples.contains(previous))
            m_project.recentTextSamples.insert(current, m_project.recentTextSamples.take(previous));
        auto points = m_project.logic.value(QStringLiteral("points")).toArray();
        for (int i = 0; i < points.size(); ++i) {
            auto point = points[i].toObject();
            auto binding = point.value(QStringLiteral("binding")).toObject();
            if (binding.value(QStringLiteral("sourceCardId")).toString() == previous) {
                binding.insert(QStringLiteral("sourceCardId"), current);
                point.insert(QStringLiteral("binding"), binding);
                points[i] = point;
            }
        }
        if (!m_project.logic.isEmpty())
            m_project.logic.insert(QStringLiteral("points"), points);
    });
    connect(m_scene, &DesignScene::modified, this, [this](const QString &key) { recordChange(key); });
    connect(m_properties, &PropertyEditor::modified, this, [this](const QString &key) {
        m_scene->refreshSlaveTables(); // a slave card's areas and initial values show in the register tables
        recordChange(key);
    });
    connect(m_properties, &PropertyEditor::projectSettingsChanged, this, [this](const QString &key) {
        applyProjectSettings();
        recordChange(key.isEmpty() ? key : QStringLiteral("project:") + key);
    });
    connect(m_properties, &PropertyEditor::message, this, &DesignerPage::notify);
}

void DesignerPage::zoomBy(qreal factor)
{
    const qreal next = m_view->transform().m11() * factor;
    if (next > 0.2 && next < 4) {
        m_view->scale(factor, factor);
    }
}

void DesignerPage::fitCanvas()
{
    const QRectF page(QPointF(-16, -16), QSizeF(m_project.canvasWidth + 32, m_project.canvasHeight + 32));
    const QSize viewport = m_view->viewport()->size();
    if (viewport.isEmpty()) {
        return;
    }
    const qreal scale = std::min({1.0, viewport.width() / page.width(), viewport.height() / page.height()});
    m_view->setTransform(QTransform::fromScale(scale, scale));
    m_view->centerOn(page.center());
}

void DesignerPage::applyProjectSettings()
{
    m_scene->setCanvasSize(QSize(m_project.canvasWidth, m_project.canvasHeight));
    m_scene->setProjectParser(m_project.parserType());
    m_scene->setBitProfiles(m_project.bitProfiles);
    m_scene->setEnumTables(m_project.enumTables);
    m_scene->setGridSize(m_project.gridSize);
}

Project DesignerPage::snapshot() const
{
    if (m_activeSnapshot)
        return *m_activeSnapshot;
    Project project = m_project;
    project.widgets = m_scene->widgetsJson();
    return project;
}

void DesignerPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_propertiesRefreshPending) {
        m_propertiesRefreshPending = false;
        m_properties->refreshForm();
    }
}

void DesignerPage::applyProjectEdit(const ProjectEdits::Mutation &mutation, const QString &mergeKey)
{
    m_activeSnapshot = nullptr;
    const auto before = snapshot();
    auto draft = before;
    mutation(draft);
    const bool enumsChanged = draft.enumTables != before.enumTables;
    const bool widgetsChanged = draft.widgets != before.widgets;
    const bool policyChanged = draft.runtimePolicy != before.runtimePolicy;
    if (draft.logic == before.logic && draft.serial == before.serial && draft.frameTemplates == before.frameTemplates &&
        !widgetsChanged && !enumsChanged && !policyChanged)
        return;
    if (before.logic != draft.logic && !draft.logic.isEmpty() && !draft.logic.contains("id"))
        draft.logic.insert("id", QUuid::createUuid().toString(QUuid::WithoutBraces));
    m_properties->applyProjectDraft(draft, widgetsChanged);
    m_project.enumTables = draft.enumTables;
    m_project.runtimePolicy = draft.runtimePolicy;
    if (enumsChanged || before.serial != draft.serial || before.parserType() != draft.parserType())
        applyProjectSettings();
    const auto scheduleOrRefreshProperties = [this] {
        if (window() && window()->isVisible() && !m_properties->isVisible()) {
            m_propertiesRefreshPending = true;
        } else {
            m_propertiesRefreshPending = false;
            m_properties->refreshForm();
        }
    };
    if (enumsChanged || widgetsChanged || before.frameTemplates != draft.frameTemplates ||
        before.serial != draft.serial) {
        scheduleOrRefreshProperties();
    } else if (before.logic != draft.logic) {
        if (!m_properties->currentItem()) {
            m_properties->updateProjectLogicSummary();
        } else if (before.logic.value(QStringLiteral("points")) != draft.logic.value(QStringLiteral("points"))) {
            scheduleOrRefreshProperties();
        }
    }
    recordChangeWithWidgets(mergeKey, widgetsChanged ? nullptr : &draft.widgets);
}

void DesignerPage::shareProjectActions(QWidget *host)
{
    host->addActions({m_saveAction, m_undoAction, m_redoAction});
}

bool DesignerPage::eventFilter(QObject *watched, QEvent *event)
{
    // QLineEdit normally accepts ShortcutOverride and consumes Undo. Route this project's keys
    // through the very same actions even while typing, excluding editors owned by modal dialogs.
    if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) &&
        !QApplication::activeModalWidget()) {
        auto *widget = qobject_cast<QWidget *>(watched);
        auto *key = static_cast<QKeyEvent *>(event);
        if (widget && key->modifiers().testFlag(Qt::ControlModifier)) {
            bool owned = false;
            for (auto *w = widget; w; w = w->isWindow() ? nullptr : w->parentWidget()) {
                if (qobject_cast<QDialog *>(w))
                    break;
                if (w == this || w->actions().contains(m_saveAction)) {
                    owned = true;
                    break;
                }
            }
            if (owned) {
                const QKeySequence pressed(key->keyCombination());
                for (auto *action : {m_saveAction, m_undoAction, m_redoAction}) {
                    if (!action->shortcuts().contains(pressed)) continue;
                    event->accept();
                    if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
                        action->trigger();
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void DesignerPage::revealCanvasItem(const QString &id)
{
    if (auto *item = m_scene->findItem(id)) {
        WidgetOutline::revealItem(item);
        m_scene->selectIds({id});
        m_view->centerOn(item);
        m_view->setFocus();
    }
}

QString DesignerPage::displayName() const
{
    const QString file = m_project.filePath.isEmpty() ? tr("未命名") : QFileInfo(m_project.filePath).fileName();
    return (m_modified ? QStringLiteral("● ") : QString()) + file;
}

void DesignerPage::setModified(bool modified)
{
    m_modified = modified;
    emit titleChanged(displayName());
    if (modified) {
        const bool keepPreview = m_keepPreviewOnNextChange;
        m_keepPreviewOnNextChange = false;
        emit projectChanged(keepPreview);
        scheduleRecoverySnapshot();
    } else {
        clearRecovery();
    }
}

void DesignerPage::setRecoveryDirectory(const QString &directory)
{
    m_lastRecoveredJson = {};
    m_lastRecoveredSourcePath.clear();
    m_recovery.setDirectory(directory);
}

void DesignerPage::setRecoveryIntervals(int debounceMs, int maxWaitMs)
{
    m_recoveryDebounceMs = std::max(1, debounceMs);
    m_recoveryMaxWaitMs = std::max(m_recoveryDebounceMs, maxWaitMs);
}

void DesignerPage::scheduleRecoverySnapshot()
{
    m_recoveryDebounce.start(m_recoveryDebounceMs);
    if (!m_recoveryMaxWait.isActive())
        m_recoveryMaxWait.start(m_recoveryMaxWaitMs);
}

void DesignerPage::flushRecoverySnapshot()
{
    m_recoveryDebounce.stop();
    m_recoveryMaxWait.stop();
    if (!m_modified) {
        clearRecovery();
        return;
    }
    const Project current = snapshot();
    const QJsonObject json = current.toJson();
    if (json == m_lastRecoveredJson && current.filePath == m_lastRecoveredSourcePath)
        return;
    if (m_recovery.saveSnapshot(current, json)) {
        m_lastRecoveredJson = json;
        m_lastRecoveredSourcePath = current.filePath;
    }
}

void DesignerPage::clearRecovery()
{
    m_recoveryDebounce.stop();
    m_recoveryMaxWait.stop();
    m_lastRecoveredJson = {};
    m_lastRecoveredSourcePath.clear();
    m_recovery.clearCurrent();
}

QList<ProjectRecoveryStore::RecoveryEntry> DesignerPage::orphanedRecoveries() const
{
    return m_recovery.scanOrphaned();
}

bool DesignerPage::loadRecovered(const ProjectRecoveryStore::RecoveryEntry &entry)
{
    Project project;
    QString error;
    if (!ProjectRecoveryStore::loadProject(entry, &project, &error)) {
        emit notify(tr("无法恢复工程"), error, true);
        return false;
    }
    if (!load(project))
        return false;
    m_savedIndex = -1;
    setModified(true);
    flushRecoverySnapshot();
    ProjectRecoveryStore::removeEntry(entry);
    const QString label = project.filePath.isEmpty() ? tr("未命名") : QFileInfo(project.filePath).fileName();
    emit notify(tr("已恢复工程"), label, false);
    return true;
}

void DesignerPage::discardRecovery(const ProjectRecoveryStore::RecoveryEntry &entry)
{
    ProjectRecoveryStore::removeEntry(entry);
}

void DesignerPage::showItemContextMenu(CanvasItem *target, const QPoint &globalPos)
{
    auto *menu = new FluentQt::RoundMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const QList<CanvasItem *> selected = m_scene->selectedCanvasItems();
    CanvasItem *single = selected.size() == 1 ? selected.first() : target;

    if (!selected.isEmpty()) {
        connect(menu->addAction(FluentQt::icon(FluentIcon::Copy), tr("复制")), &QAction::triggered, this,
                &DesignerPage::copy);
    }
    connect(menu->addAction(FluentQt::icon(FluentIcon::Paste), tr("粘贴")), &QAction::triggered, this,
            &DesignerPage::paste);
    if (!selected.isEmpty()) {
        connect(menu->addAction(FluentQt::icon(FluentIcon::Delete), tr("删除")), &QAction::triggered, m_scene,
                &DesignScene::deleteSelected);
    }

    if (single && selected.size() == 1) {
        if (CanvasItem *parent = single->containerParent()) {
            menu->addSeparator();
            connect(menu->addAction(FluentQt::icon(FluentIcon::Return), tr("移出容器")), &QAction::triggered, this,
                    [this, single, parent]() {
                        parent->removeChild(single);
                        single->snapToGrid();
                        emit m_scene->itemPropertiesChanged(single);
                        emit m_scene->modified();
                    });
            const bool tabs = parent->typeName() == QLatin1String("TabWidget");
            QList<CanvasItem *> siblings;
            for (CanvasItem *c : parent->containerChildren()) {
                if (!tabs || c->tabIndex() == single->tabIndex()) {
                    siblings.append(c);
                }
            }
            const int idx = int(siblings.indexOf(single));
            if (idx > 0) {
                connect(menu->addAction(FluentQt::icon(FluentIcon::Up), tr("在容器内上移")), &QAction::triggered, this,
                        [this, single, parent]() {
                            if (parent->moveChildBy(single, -1)) {
                                emit m_scene->modified();
                            }
                        });
            }
            if (idx >= 0 && idx + 1 < siblings.size()) {
                connect(menu->addAction(FluentQt::icon(FluentIcon::Down), tr("在容器内下移")), &QAction::triggered,
                        this, [this, single, parent]() {
                            if (parent->moveChildBy(single, 1)) {
                                emit m_scene->modified();
                            }
                        });
            }
            if (tabs) {
                const QStringList pages = parent->tabPageNames();
                if (pages.size() > 1) {
                    auto *sub = new FluentQt::RoundMenu(tr("移动到分页"), menu);
                    for (int i = 0; i < pages.size(); ++i) {
                        QAction *a = sub->addAction(pages.at(i));
                        a->setEnabled(i != single->tabIndex());
                        connect(a, &QAction::triggered, this, [this, single, parent, i]() {
                            if (parent->moveChildToTab(single, i)) {
                                emit m_scene->modified();
                            }
                        });
                    }
                    menu->addMenu(sub);
                }
            }
            connect(menu->addAction(tr("选中父容器")), &QAction::triggered, this, [this, parent]() {
                m_scene->clearSelection();
                parent->setSelected(true);
            });
        }
        if (single->isContainer() && !single->containerChildren().isEmpty()) {
            menu->addSeparator();
            connect(menu->addAction(tr("选中子控件")), &QAction::triggered, this, [this, single]() {
                m_scene->clearSelection();
                for (CanvasItem *c : single->containerChildren()) {
                    if (c->isVisible()) {
                        c->setSelected(true);
                    }
                }
            });
        }
    }
    menu->exec(globalPos, true);
}

void DesignerPage::rememberEndpoint(const QString &connectionId, const QString &endpoint)
{
    m_activeSnapshot = nullptr;
    if (connectionId.isEmpty())
        return;
    auto &recent = m_project.recentEndpoints[connectionId];
    if (!recent.contains(endpoint)) {
        if (recent.size() >= 16)
            recent.removeFirst();
        recent.append(endpoint);
    }
}

void DesignerPage::rememberTextSample(const QString &connectionId, const Message &message)
{
    m_activeSnapshot = nullptr;
    m_project.recentTextSamples.insert(connectionId, message);
}

void DesignerPage::addPointFromPreview(const QJsonObject &binding, const QString &name)
{
    m_keepPreviewOnNextChange = true;
    m_properties->addDataPoint(binding, name);
    m_keepPreviewOnNextChange = false;
}

bool DesignerPage::load(const Project &project)
{
    m_activeSnapshot = nullptr;
    m_propertiesRefreshPending = false;
    QString error;
    if (!project.filePath.trimmed().isEmpty()) {
        SidecarPluginRegistry::instance().discoverPluginsForProjectPath(project.filePath);
        SvgWidgetPackRegistry::instance().discoverPacksForProjectPath(project.filePath);
    } else if (!project.assetBaseDirOverride().isEmpty()) {
        SidecarPluginRegistry::instance().discoverPluginsForProjectDir(project.assetBaseDirOverride());
        SvgWidgetPackRegistry::instance().discoverPacksForProjectDir(project.assetBaseDirOverride());
    } else {
        SidecarPluginRegistry::instance().discoverPluginsForProjectDir({});
        SvgWidgetPackRegistry::instance().discoverPacksForProjectDir({});
    }
    m_scene->setAssetBaseDir(project.assetBaseDir());
    internMissingPackPlaceholders(project.widgets);
    if (!m_scene->loadWidgets(project.widgets, &error)) {
        emit notify(tr("无法打开工程"), error, true);
        return false;
    }
    m_project = project;
    m_properties->showItem(nullptr);
    m_properties->setProject(&m_project);
    m_aiAssistant->clearConversation();
    m_aiAssistant->setSelectedItems({});
    applyProjectSettings();
    m_outline->rebuild();
    // Once the view has its size: a page larger than the view opens fitted.
    QTimer::singleShot(0, this, [this]() { fitCanvas(); });
    resetHistory();
    setModified(false);
    emit projectChanged();
    return true;
}

void DesignerPage::applyAiProject(const Project &patched, const QStringList &selectIds)
{
    m_activeSnapshot = nullptr;
    m_propertiesRefreshPending = false;
    m_properties->showItem(nullptr);
    Project updated = patched;
    if (updated.filePath.isEmpty() && !m_project.assetBaseDirOverride().isEmpty()) {
        updated.setAssetBaseDir(m_project.assetBaseDirOverride());
    }
    m_scene->setAssetBaseDir(updated.assetBaseDir());
    QString error;
    internMissingPackPlaceholders(updated.widgets);
    if (!m_scene->loadWidgets(updated.widgets, &error)) {
        emit notify(tr("无法应用 AI 变更"), error, true);
        return;
    }
    m_project = updated;
    m_properties->setProject(&m_project);
    applyProjectSettings();
    m_scene->selectIds(selectIds);
    m_aiAssistant->setSelectedItems(m_scene->selectedCanvasItems());
    recordChange();
    emit notify(tr("已应用 AI 变更"), tr("可按 Ctrl+Z 撤销此次修改"), false);
}

void DesignerPage::openSidecarPluginManager()
{
    const QString pluginAnchor =
        !m_project.filePath.trimmed().isEmpty() ? m_project.filePath : m_project.assetBaseDirOverride();
    SidecarPluginRegistry::instance().discoverPluginsForProjectPath(pluginAnchor);
    const Project current = snapshot();
    SidecarPluginDialog dialog(pluginAnchor, current.widgets, window());
    connect(&dialog, &SidecarPluginDialog::pluginsChanged, this, [this]() { m_properties->refreshForm(); });
    connect(&dialog, &SidecarPluginDialog::importPointsRequested, this,
            [this](const QString &pluginId, const QString &cardId, const QList<SidecarPointDecl> &points) {
                if (points.isEmpty())
                    return;
                QString targetCardId = cardId;
                if (targetCardId.isEmpty()) {
                    visitWidgets(snapshot().widgets, [&](const QJsonObject &widget) {
                        if (widget.value(QStringLiteral("type")).toString() != QLatin1String("PluginConfigCard"))
                            return true;
                        const QString pid = widget.value(QStringLiteral("properties"))
                                                .toObject()
                                                .value(QStringLiteral("pluginId"))
                                                .toString()
                                                .trimmed();
                        if (pid == pluginId) {
                            targetCardId = widget.value(QStringLiteral("id")).toString();
                            return false;
                        }
                        return true;
                    });
                }
                if (targetCardId.isEmpty()) {
                    emit warning(tr("请先放置协议插件连接卡片"),
                                 tr("请先在画布上拖入插件 ID 为 %1 的协议插件连接卡片，再导入声明点。").arg(pluginId));
                    return;
                }
                const auto pluginInfo = SidecarPluginRegistry::instance().findPlugin(pluginId);
                const QString groupName = pluginInfo && !pluginInfo->name.isEmpty() ? pluginInfo->name : pluginId;
                int added = 0;
                int skipped = 0;
                applyProjectEdit([&](Project &draft) {
                    QJsonArray existingPoints = draft.logic.value(QStringLiteral("points")).toArray();
                    QSet<QString> existingNames;
                    QSet<QString> existingCardAddrs;
                    for (const QJsonValue &entry : existingPoints) {
                        const QJsonObject pt = entry.toObject();
                        const QString name = pt.value(QStringLiteral("name")).toString().trimmed();
                        if (!name.isEmpty())
                            existingNames.insert(name);
                        const QJsonObject binding = pt.value(QStringLiteral("binding")).toObject();
                        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin &&
                            binding.value(QStringLiteral("sourceCardId")).toString() == targetCardId) {
                            const QString addr =
                                binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("address")).toString().trimmed();
                            if (!addr.isEmpty())
                                existingCardAddrs.insert(addr);
                        }
                    }
                    for (const SidecarPointDecl &decl : points) {
                        if (existingCardAddrs.contains(decl.address)) {
                            ++skipped;
                            continue;
                        }
                        const QString baseName = decl.label.isEmpty() ? decl.address : decl.label;
                        QString candidate = baseName;
                        for (int suffix = 2; existingNames.contains(candidate); ++suffix)
                            candidate = QStringLiteral("%1_%2").arg(baseName).arg(suffix);
                        existingNames.insert(candidate);
                        existingCardAddrs.insert(decl.address);

                        QJsonObject pluginObj{
                            {QStringLiteral("address"), decl.address},
                            {QStringLiteral("dataType"), decl.dataType},
                            {QStringLiteral("periodMs"), 0},
                            {QStringLiteral("access"), decl.access},
                        };
                        QJsonObject bindingObj{
                            {QStringLiteral("parseMode"), ParseMode::Plugin},
                            {QStringLiteral("sourceCardId"), targetCardId},
                            {QStringLiteral("plugin"), pluginObj},
                        };
                        QJsonObject ptObj{
                            {QStringLiteral("name"), candidate},
                            {QStringLiteral("group"), groupName},
                            {QStringLiteral("binding"), bindingObj},
                        };
                        if (!decl.unit.isEmpty())
                            ptObj.insert(QStringLiteral("unit"), decl.unit);
                        existingPoints.append(ptObj);
                        ++added;
                    }
                    if (added > 0) {
                        draft.logic.insert(QStringLiteral("points"), existingPoints);
                        addDataPointGroup(draft, groupName);
                    }
                });
                if (added > 0) {
                    emit notify(tr("已导入协议插件数据点"),
                                tr("成功导入 %1 个数据点（跳过 %2 个已存在点位）").arg(added).arg(skipped), false);
                } else {
                    emit warning(tr("未新增数据点"), tr("该插件的所有声明点位已存在于工程数据点中。"));
                }
            });
    dialog.exec();
}

// ---------------------------------------------------------------------------
// Undo and redo
// ---------------------------------------------------------------------------

void DesignerPage::resetHistory()
{
    m_history = {HistoryStep{snapshot().toJson(), editorPages()}};
    m_historyIndex = 0;
    m_savedIndex = 0;
    m_lastMergeKey.clear();
    m_pasteContent.clear();
    m_pasteCount = 0;
    updateEditActions();
}

void DesignerPage::recordChange(const QString &mergeKey)
{
    recordChangeWithWidgets(mergeKey, nullptr);
}

void DesignerPage::recordChangeWithWidgets(const QString &mergeKey, const QJsonArray *knownWidgets)
{
    m_activeSnapshot = nullptr;
    Project committed = m_project;
    committed.widgets = knownWidgets ? *knownWidgets : m_scene->widgetsJson();
    const QJsonObject state = committed.toJson();
    if (state == m_history.at(m_historyIndex).project) {
        return; // a click that moved nothing
    }
    // Check widgetsChanged BEFORE `if (merge)` overwrites m_history[m_historyIndex].
    const bool widgetsChanged =
        state.value(QStringLiteral("widgets")) != m_history.at(m_historyIndex).project.value(QStringLiteral("widgets"));
    // A burst of edits is one step, but never folded into the saved design, which undo must still reach.
    const bool merge = !mergeKey.isEmpty() && mergeKey == m_lastMergeKey && m_historyIndex > 0 &&
                       m_historyIndex + 1 == m_history.size() && m_historyIndex != m_savedIndex;
    if (merge) {
        m_history[m_historyIndex] = {state, editorPages()};
    } else {
        m_history.erase(m_history.begin() + m_historyIndex + 1, m_history.end());
        if (m_savedIndex > m_historyIndex) {
            m_savedIndex = -1;
        }
        m_history.append(HistoryStep{state, editorPages()});
        ++m_historyIndex;
        if (m_history.size() > kHistoryLimit) {
            m_history.removeFirst();
            --m_historyIndex;
            m_savedIndex = std::max(-1, m_savedIndex - 1);
        }
    }
    m_lastMergeKey = mergeKey;
    if (widgetsChanged)
        m_outline->rebuild();
    const QScopedValueRollback<const Project *> snapGuard(m_activeSnapshot, &committed);
    setModified(m_historyIndex != m_savedIndex);
    updateEditActions();
}

void DesignerPage::undo()
{
    emit finishProjectField();
    if (canUndo()) {
        restore(m_historyIndex - 1);
    }
}

void DesignerPage::redo()
{
    emit finishProjectField();
    if (canRedo()) {
        restore(m_historyIndex + 1);
    }
}

QHash<QString, int> DesignerPage::editorPages() const
{
    QHash<QString, int> pages;
    for (const CanvasItem *item : m_scene->allItems()) {
        if (item->typeName() == QLatin1String("TabWidget"))
            pages.insert(item->widgetId(), item->editorPage());
    }
    return pages;
}

void DesignerPage::restore(int index)
{
    m_activeSnapshot = nullptr;
    m_propertiesRefreshPending = false;
    QStringList selected;
    for (const CanvasItem *item : m_scene->selectedCanvasItems()) {
        selected.append(item->widgetId());
    }
    const auto &step = m_history.at(index);
    Project project = Project::fromTrustedJson(step.project);
    project.filePath = m_project.filePath;
    if (project.filePath.isEmpty() && !m_project.assetBaseDirOverride().isEmpty()) {
        project.setAssetBaseDir(m_project.assetBaseDirOverride());
    }
    project.recentEndpoints = m_project.recentEndpoints;
    project.recentTextSamples = m_project.recentTextSamples;
    m_scene->setAssetBaseDir(project.assetBaseDir());
    m_properties->showItem(nullptr);
    QString error;
    internMissingPackPlaceholders(project.widgets);
    if (!m_scene->loadWidgets(project.widgets, &error)) {
        emit notify(tr("无法撤销"), error, true);
        return;
    }
    m_historyIndex = index;
    m_lastMergeKey.clear();
    m_project = project;
    m_properties->setProject(&m_project);
    applyProjectSettings();
    {
        const QSignalBlocker blocker(m_scene);
        for (CanvasItem *item : m_scene->allItems()) {
            const auto it = step.editorPages.constFind(item->widgetId());
            if (it != step.editorPages.constEnd())
                item->setEditorPage(it.value());
        }
    }
    m_scene->selectIds(selected);
    m_outline->rebuild();
    const bool modified = m_historyIndex != m_savedIndex;
    setModified(modified);
    if (!modified) {
        emit projectChanged(); // back at the saved design, but still not the design the preview has
    }
    updateEditActions();
}

void DesignerPage::updateEditActions()
{
    if (!m_undoAction) {
        return;
    }
    m_undoAction->setEnabled(canUndo());
    m_redoAction->setEnabled(canRedo());
    m_copyAction->setEnabled(!m_scene->selectedCanvasItems().isEmpty());
}

// ---------------------------------------------------------------------------
// Copy and paste
// ---------------------------------------------------------------------------

void DesignerPage::copy()
{
    const auto widgets = copyTemplateReferences(m_project, m_scene->selectionJson());
    if (widgets.isEmpty()) {
        return;
    }
    const auto templates = referencedFrameTemplates(m_project.frameTemplates, widgets);
    const auto tables = referencedEnums(m_project.enumTables, widgets);
    QJsonObject document{{QStringLiteral("version"), Project::formatVersion(widgets, {}, templates, tables)},
                         {QStringLiteral("widgets"), widgets}};
    const QStringList features = Project::requiredFeatures(widgets);
    if (!features.isEmpty()) {
        QJsonArray featureArray;
        for (const QString &feature : features) {
            featureArray.append(feature);
        }
        document.insert(QStringLiteral("requiredFeatures"), featureArray);
    }
    document.insert(QStringLiteral("assetBaseDir"), m_project.assetBaseDir());
    if (!templates.isEmpty())
        document.insert(QStringLiteral("frameTemplates"), templates);
    if (!tables.isEmpty())
        document.insert(QStringLiteral("enumTables"), tables);
    const QByteArray json = QJsonDocument(document).toJson(QJsonDocument::Compact);
    auto *mime = new QMimeData;
    mime->setData(QLatin1String(WidgetsClipboardType), json);
    mime->setText(QString::fromUtf8(json));
    QGuiApplication::clipboard()->setMimeData(mime);
}

void DesignerPage::paste()
{
    m_activeSnapshot = nullptr;
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    QByteArray content;
    std::optional<QJsonObject> document;
    if (mime && mime->hasFormat(QLatin1String(WidgetsClipboardType))) {
        content = mime->data(QLatin1String(WidgetsClipboardType));
        document = clipboardDocument(content, false);
    }
    if (!document && mime && mime->hasText()) {
        content = mime->text().toUtf8();
        document = clipboardDocument(content, true);
    }
    // Checked as opening a project checks them; a link card's frame format against this project's mode.
    if (document) {
        const auto enums = document->value(QStringLiteral("enumTables"));
        if (enums.isUndefined() || enums.isObject()) {
            auto definitions = referencedEnums(m_project.enumTables, document->value(QStringLiteral("widgets")).toArray());
            const auto incoming = enums.toObject();
            for (auto it = incoming.begin(); it != incoming.end(); ++it)
                definitions.insert(it.key(), it.value());
            if (!definitions.isEmpty())
                document->insert(QStringLiteral("enumTables"), definitions);
        }
        document->insert(QStringLiteral("serial"), QJsonObject{{QStringLiteral("parser"), m_project.parserType()},
                                                               {QStringLiteral("parserConfig"), m_project.parserConfig()}});
        const auto library = document->value(QStringLiteral("frameTemplates"));
        if (library.isUndefined() || library.isObject()) {
            auto definitions = library.toObject();
            auto missing = referencedFrameTemplates(m_project.frameTemplates,
                                                      document->value(QStringLiteral("widgets")).toArray());
            for (const auto &id : definitions.keys())
                missing.remove(id);
            mergeFrameTemplateLibrary(definitions, missing);
            if (!definitions.isEmpty())
                document->insert(QStringLiteral("frameTemplates"), definitions);
        }
    }
    Project clipboard;
    QString error;
    if (!document || !Project::fromJson(*document, &clipboard, &error, true) || clipboard.widgets.isEmpty()) {
        emit warning(tr("剪贴板里没有可粘贴的控件"), error);
        return;
    }
    const QList<CanvasItem *> selected = m_scene->selectedCanvasItems();
    CanvasItem *container = selected.size() == 1 && selected.first()->isContainer() ? selected.first() : nullptr;
    const QString target = container ? container->widgetId() : QString();
    m_pasteCount = content == m_pasteContent && target == m_pasteTarget ? m_pasteCount + 1 : 1;
    m_pasteContent = content;
    m_pasteTarget = target;
    const auto previous = m_project.frameTemplates;
    const auto previousEnums = m_project.enumTables;
    const auto sourceBase = document->value(QStringLiteral("assetBaseDir")).toString();
    if (QDir::isAbsolutePath(sourceBase))
        clipboard.widgets = rebasedAssets(clipboard.widgets, QDir(sourceBase), QDir(m_project.assetBaseDir()));
    clipboard.widgets = importEnumReferences(clipboard.widgets, clipboard.enumTables, m_project.enumTables);
    m_scene->setEnumTables(m_project.enumTables);
    m_project.frameTemplates = importClipboardFrameTemplates(clipboard, previous);
    if (m_scene->paste(clipboard.widgets, container, m_pasteCount).isEmpty()) {
        m_project.frameTemplates = previous;
        m_project.enumTables = previousEnums;
        m_scene->setEnumTables(previousEnums);
    }
}

bool DesignerPage::maybeSave()
{
    emit finishProjectField();
    if (!m_modified) {
        return true;
    }
    FluentQt::MessageBox box(tr("保存更改？"), tr("“%1”有未保存的更改。").arg(displayName().remove(QStringLiteral("● "))),
                             window());
    box.yesButton()->setText(tr("保存"));
    box.cancelButton()->setText(tr("取消"));
    auto *discard = new FluentQt::PushButton(box.buttonGroup());
    discard->setText(tr("不保存"));
    initExtraDialogButton(discard);
    // Stretch 1, like the box's own buttons, so the three share the row evenly.
    box.buttonLayout()->insertWidget(1, discard, 1, Qt::AlignVCenter);
    bool discarded = false;
    connect(discard, &QPushButton::clicked, &box, [&box, &discarded]() {
        discarded = true;
        box.reject();
    });
    if (box.exec() == QDialog::Accepted) {
        return save();
    }
    return discarded;
}

bool DesignerPage::newProject()
{
    if (!maybeSave()) {
        return false;
    }
    load(blankProject());
    return true;
}

void DesignerPage::showRecentProjectsMenu(const QPoint &globalPos)
{
    auto *menu = new FluentQt::RoundMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const QStringList recent = loadRecentProjects();
    if (recent.isEmpty()) {
        QAction *empty = menu->addAction(tr("暂无最近打开的工程"));
        empty->setEnabled(false);
    } else {
        for (const QString &file : recent) {
            const QFileInfo info(file);
            QAction *entry = menu->addAction(
                QStringLiteral("%1  (%2)").arg(info.fileName(), info.dir().dirName()));
            entry->setToolTip(QDir::toNativeSeparators(file));
            connect(entry, &QAction::triggered, this, [this, file]() { openProject(file); });
        }
        menu->addSeparator();
        QAction *clearAct = menu->addAction(tr("清空最近列表"));
        connect(clearAct, &QAction::triggered, this, []() { QSettings().remove(RecentProjectsKey); });
    }
    menu->exec(globalPos.isNull() ? QCursor::pos() : globalPos, true);
}

bool DesignerPage::openProject(const QString &path)
{
    if (!path.isEmpty() && SealedProject::isSealedProjectPath(path)) {
        const QString msg = tr("“%1”为已签封的只读运行包 (.uidpk)，仅可在 FluentHMI Runtime 中运行，不支持在 Studio 中编辑或反编译。");
        emit warning(tr("只读运行包"), msg.arg(QFileInfo(path).fileName()));
        return false;
    }
    if (!maybeSave()) {
        return false;
    }
    QString file = path;
    if (file.isEmpty()) {
        const QString remembered = QSettings().value(LastProjectDirKey).toString();
        const QString startDir = !remembered.isEmpty() && QDir(remembered).exists()
                                     ? remembered
                                     : (m_project.filePath.isEmpty() ? QString() : QFileInfo(m_project.filePath).absolutePath());
        file = QFileDialog::getOpenFileName(this, tr("打开工程"), startDir, projectFilter());
        if (file.isEmpty()) {
            return false;
        }
    }
    Project project;
    QString error;
    if (!Project::loadForEditing(file, &project, &error)) {
        emit notify(tr("无法打开工程"), error, true);
        return false;
    }
    load(project);
    rememberProjectPath(file);
    emit notify(tr("已打开"), QFileInfo(file).fileName(), false);
    return true;
}

bool DesignerPage::openProjectAsTemplate(const QString &templatePath)
{
    if (templatePath.trimmed().isEmpty()) {
        return false;
    }
    if (SealedProject::isSealedProjectPath(templatePath)) {
        const QString msg = tr("“%1”为已签封的只读运行包 (.uidpk)，仅可在 FluentHMI Runtime 中运行，不支持在 Studio 中编辑或反编译。");
        emit warning(tr("只读运行包"), msg.arg(QFileInfo(templatePath).fileName()));
        return false;
    }
    if (!maybeSave()) {
        return false;
    }
    Project project;
    QString error;
    if (!Project::load(templatePath, &project, &error)) {
        emit notify(tr("无法打开模板"), error, true);
        return false;
    }
    const QString templateDir = QFileInfo(templatePath).absolutePath();
    project.filePath.clear();
    project.setAssetBaseDir(templateDir);
    if (!load(project)) {
        return false;
    }
    emit notify(tr("已从模板新建工程"), tr("“%1”已作为未保存副本打开，保存时将提示选择新位置").arg(project.appName), false);
    return true;
}

bool DesignerPage::save()
{
    emit finishProjectField();
    return m_project.filePath.isEmpty() ? saveAs() : saveTo(m_project.filePath);
}

bool DesignerPage::saveAs()
{
    emit finishProjectField();
    QString suggested = m_project.filePath;
    if (suggested.isEmpty()) {
        const QString remembered = QSettings().value(LastProjectDirKey).toString();
        const QString baseName = m_project.appName + QStringLiteral(".uidp");
        suggested = !remembered.isEmpty() && QDir(remembered).exists() ? QDir(remembered).filePath(baseName) : baseName;
    }
    QString file = QFileDialog::getSaveFileName(this, tr("保存工程"), suggested, projectFilter());
    if (file.isEmpty()) {
        return false;
    }
    if (QFileInfo(file).suffix().isEmpty()) {
        file += QStringLiteral(".uidp");
    }
    return saveTo(file);
}

namespace {

bool preserveProjectLocalWidgetPacks(const Project &project, const QString &oldResourceAnchorDir, const QDir &oldBase,
                                     const QDir &newBase, QStringList *createdFiles, bool *createdPackDir,
                                     QString *error)
{
    QHash<QString, QSet<QString>> requiredWidgetTypesByPack;
    visitWidgets(project.widgets, [&requiredWidgetTypesByPack](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        if (isExtensionPackWidgetType(type)) {
            const QString packId = packIdFromWidgetType(type);
            if (!packId.isEmpty()) {
                requiredWidgetTypesByPack[packId].insert(type);
            }
        }
        return true;
    });
    if (requiredWidgetTypesByPack.isEmpty()) {
        return true;
    }

    const auto readValidatedPack = [](const QString &filePath, const QString &expectedPackId,
                                      WidgetPackInfo *infoOut, QByteArray *bytesOut, QString *errOut) -> bool {
        const QFileInfo fi(filePath);
        if (filePath.isEmpty() || !fi.isFile() || !fi.isReadable()) {
            if (errOut) {
                *errOut = QCoreApplication::translate("fhmi", "文件不存在或无法读取");
            }
            return false;
        }
        if (fi.size() > SvgWidgetPackRegistry::MaxPackFileBytes) {
            if (errOut) {
                *errOut = QCoreApplication::translate("fhmi", "控件包文件超过 4 MiB 上限");
            }
            return false;
        }
        QFile f(filePath);
        if (!f.open(QIODevice::ReadOnly)) {
            if (errOut) {
                *errOut = f.errorString();
            }
            return false;
        }
        const QByteArray raw = f.read(SvgWidgetPackRegistry::MaxPackFileBytes + 1);
        f.close();
        if (raw.size() > SvgWidgetPackRegistry::MaxPackFileBytes) {
            if (errOut) {
                *errOut = QCoreApplication::translate("fhmi", "控件包文件超过 4 MiB 上限");
            }
            return false;
        }
        WidgetPackInfo info;
        QString parseErr;
        if (!SvgWidgetPackRegistry::validatePackBytes(raw, fi.absoluteFilePath(), QStringLiteral("project"), &info,
                                                      &parseErr)) {
            if (errOut) {
                *errOut = parseErr;
            }
            return false;
        }
        if (!expectedPackId.isEmpty() && info.packId != expectedPackId) {
            if (errOut) {
                *errOut = QCoreApplication::translate("fhmi", "控件包标识不匹配（预期 %1，实际 %2）")
                              .arg(expectedPackId, info.packId);
            }
            return false;
        }
        if (infoOut) {
            *infoOut = std::move(info);
        }
        if (bytesOut) {
            *bytesOut = raw;
        }
        return true;
    };

    QHash<QString, QByteArray> packsToCopy;
    if (!oldResourceAnchorDir.trimmed().isEmpty()) {
        const QDir oldPackDir(oldBase.filePath(QStringLiteral("widget-packs")));
        if (oldPackDir.exists()) {
            const QFileInfoList entries =
                oldPackDir.entryInfoList({QStringLiteral("*.fhmipack")}, QDir::Files | QDir::Readable, QDir::Name);
            for (const QFileInfo &entry : entries) {
                WidgetPackInfo info;
                QByteArray raw;
                if (readValidatedPack(entry.absoluteFilePath(), {}, &info, &raw, nullptr) &&
                    requiredWidgetTypesByPack.contains(info.packId)) {
                    packsToCopy.insert(info.packId, std::move(raw));
                }
            }
        }
    }

    QStringList sortedRefPackIds = requiredWidgetTypesByPack.keys();
    sortedRefPackIds.sort();
    const auto &registry = SvgWidgetPackRegistry::instance();
    for (const QString &packId : std::as_const(sortedRefPackIds)) {
        if (packsToCopy.contains(packId)) {
            continue;
        }
        const auto packInfo = registry.findPack(packId);
        if (packInfo && packInfo->sourceTier == QLatin1String("project")) {
            WidgetPackInfo info;
            QByteArray raw;
            QString readErr;
            if (packInfo->filePath.isEmpty() ||
                !readValidatedPack(packInfo->filePath, packId, &info, &raw, &readErr)) {
                if (error) {
                    *error = QCoreApplication::translate("fhmi", "无法读取工程控件包 %1：%2")
                                 .arg(packId, readErr.isEmpty() ? QCoreApplication::translate("fhmi", "文件不存在或无法读取")
                                                                : readErr);
                }
                return false;
            }
            packsToCopy.insert(packId, std::move(raw));
        }
    }
    if (packsToCopy.isEmpty()) {
        return true;
    }

    const QString destPackDirPath = newBase.filePath(QStringLiteral("widget-packs"));
    const QDir destPackDir(destPackDirPath);
    QHash<QString, WidgetPackInfo> existingDestPackInfos;
    if (destPackDir.exists()) {
        const QFileInfoList entries =
            destPackDir.entryInfoList({QStringLiteral("*.fhmipack")}, QDir::Files | QDir::Readable, QDir::Name);
        for (const QFileInfo &entry : entries) {
            WidgetPackInfo info;
            if (readValidatedPack(entry.absoluteFilePath(), {}, &info, nullptr, nullptr) &&
                requiredWidgetTypesByPack.contains(info.packId)) {
                existingDestPackInfos.insert(info.packId, std::move(info));
            }
        }
    }

    QStringList missingDestPackIds;
    for (const QString &packId : std::as_const(sortedRefPackIds)) {
        if (!packsToCopy.contains(packId)) {
            continue;
        }
        if (const auto destIt = existingDestPackInfos.constFind(packId); destIt != existingDestPackInfos.cend()) {
            QStringList requiredTypes(requiredWidgetTypesByPack.value(packId).cbegin(),
                                      requiredWidgetTypesByPack.value(packId).cend());
            requiredTypes.sort();
            for (const QString &reqType : std::as_const(requiredTypes)) {
                if (!destIt->widgetTypes.contains(reqType)) {
                    if (error) {
                        *error = QCoreApplication::translate("fhmi", "目标目录中的控件包 %1 与当前工程不兼容（缺少控件 %2），请先处理冲突后再保存")
                                     .arg(packId, reqType);
                    }
                    return false;
                }
            }
            continue;
        }
        missingDestPackIds.append(packId);
    }
    if (missingDestPackIds.isEmpty()) {
        return true;
    }

    // Fail before creating/writing anything if a pre-existing file occupies any destination pack path.
    for (const QString &packId : std::as_const(missingDestPackIds)) {
        const QString destFilePath = destPackDir.filePath(packId + QStringLiteral(".fhmipack"));
        if (QFileInfo::exists(destFilePath)) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "目标位置已存在同名控件包文件 %1，无法覆盖")
                             .arg(QFileInfo(destFilePath).fileName());
            }
            return false;
        }
    }

    const bool hadDestPackDir = destPackDir.exists();
    if (!hadDestPackDir && !QDir().mkpath(destPackDirPath)) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "无法创建工程控件包目录：%1").arg(destPackDirPath);
        }
        return false;
    }
    if (createdPackDir && !hadDestPackDir) {
        *createdPackDir = true;
    }

    for (const QString &packId : std::as_const(missingDestPackIds)) {
        const QString destFilePath = destPackDir.filePath(packId + QStringLiteral(".fhmipack"));
        if (QFileInfo::exists(destFilePath)) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "目标位置已存在同名控件包文件 %1，无法覆盖")
                             .arg(QFileInfo(destFilePath).fileName());
            }
            return false;
        }
        QSaveFile out(destFilePath);
        if (!out.open(QIODevice::WriteOnly)) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "无法复制工程控件包 %1：%2").arg(packId, out.errorString());
            }
            return false;
        }
        const QByteArray &bytes = packsToCopy.value(packId);
        if (out.write(bytes) != bytes.size() || !out.commit()) {
            out.cancelWriting();
            if (error) {
                *error = QCoreApplication::translate("fhmi", "保存工程控件包 %1 失败：%2").arg(packId, out.errorString());
            }
            return false;
        }
        if (createdFiles) {
            createdFiles->append(destFilePath);
        }
    }
    return true;
}

#if defined(Q_OS_WIN)
constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif

bool isSymLinkOrJunction(const QFileInfo &fi)
{
    return fi.isSymLink() || fi.isJunction();
}

bool isPluginPathStrictlyInside(const QString &canonicalRoot, const QString &candidateCanonical)
{
    if (canonicalRoot.isEmpty() || candidateCanonical.isEmpty())
        return false;
    if (candidateCanonical.compare(canonicalRoot, kFsCase) == 0)
        return true;
    const QString prefix = canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
    return candidateCanonical.startsWith(prefix, kFsCase);
}

bool arePluginDirectoriesIdentical(const QString &srcDir, const QString &dstDir)
{
    const QFileInfo srcFi(srcDir);
    const QFileInfo dstFi(dstDir);
    if (isSymLinkOrJunction(srcFi) || !srcFi.exists() || !srcFi.isDir() ||
        isSymLinkOrJunction(dstFi) || !dstFi.exists() || !dstFi.isDir())
        return false;
    const QString srcCanonical = srcFi.canonicalFilePath();
    const QString dstCanonical = dstFi.canonicalFilePath();
    if (srcCanonical.isEmpty() || dstCanonical.isEmpty())
        return false;
    if (srcCanonical.compare(dstCanonical, kFsCase) == 0)
        return true;

    const auto collectTree = [](const QString &rootCanonical, QSet<QString> *dirsOut,
                                QHash<QString, QString> *filesOut) -> bool {
        QDir rootDir(rootCanonical);
        QDirIterator it(rootCanonical, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            if (isSymLinkOrJunction(fi))
                return false;
            if (!fi.isDir() && !fi.isFile())
                return false;
            const QString entryCanonical = fi.canonicalFilePath();
            if (entryCanonical.isEmpty() || !isPluginPathStrictlyInside(rootCanonical, entryCanonical))
                return false;
            QString rel = QDir::fromNativeSeparators(rootDir.relativeFilePath(entryCanonical));
#if defined(Q_OS_WIN)
            rel = rel.toLower();
#endif
            if (fi.isDir())
                dirsOut->insert(rel);
            else
                filesOut->insert(rel, entryCanonical);
        }
        return true;
    };

    QSet<QString> srcDirs;
    QSet<QString> dstDirs;
    QHash<QString, QString> srcFiles;
    QHash<QString, QString> dstFiles;
    if (!collectTree(srcCanonical, &srcDirs, &srcFiles) || !collectTree(dstCanonical, &dstDirs, &dstFiles))
        return false;
    if (srcDirs != dstDirs || srcFiles.size() != dstFiles.size())
        return false;

    for (auto it = srcFiles.constBegin(); it != srcFiles.constEnd(); ++it) {
        const auto dstIt = dstFiles.constFind(it.key());
        if (dstIt == dstFiles.constEnd())
            return false;
        const QFileInfo sInfo(it.value());
        const QFileInfo dInfo(dstIt.value());
        if (sInfo.size() != dInfo.size())
            return false;
        QFile sf(it.value());
        QFile df(dstIt.value());
        if (!sf.open(QIODevice::ReadOnly) || !df.open(QIODevice::ReadOnly))
            return false;
        while (!sf.atEnd() || !df.atEnd()) {
            const QByteArray sb = sf.read(65536);
            const QByteArray db = df.read(65536);
            if (sf.error() != QFileDevice::NoError || df.error() != QFileDevice::NoError || sb != db)
                return false;
            if (sb.isEmpty() && db.isEmpty())
                break;
        }
    }
    return true;
}

bool copyPluginDirectoryStrictly(const QString &srcDir, const QString &dstDir, QString *error)
{
    const QFileInfo srcFi(srcDir);
    if (isSymLinkOrJunction(srcFi)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "协议插件目录不允许为符号链接：%1")
                         .arg(QDir::toNativeSeparators(srcDir));
        return false;
    }
    const QString srcCanonical = srcFi.canonicalFilePath();
    if (srcCanonical.isEmpty() || !QFileInfo(srcCanonical).isDir()) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法读取协议插件目录：%1").arg(QDir::toNativeSeparators(srcDir));
        return false;
    }
    QDir dst(dstDir);
    if (!dst.exists() && !dst.mkpath(QStringLiteral("."))) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法创建协议插件目录：%1").arg(QDir::toNativeSeparators(dstDir));
        return false;
    }
    QDirIterator it(srcCanonical, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        if (isSymLinkOrJunction(fi)) {
            if (error)
                *error = QCoreApplication::translate("fhmi", "协议插件不允许包含符号链接：%1").arg(fi.fileName());
            return false;
        }
        const QString entryCanonical = fi.canonicalFilePath();
        if (entryCanonical.isEmpty() || !isPluginPathStrictlyInside(srcCanonical, entryCanonical)) {
            if (error)
                *error = QCoreApplication::translate("fhmi", "协议插件包含越界路径或非法符号链接：%1").arg(fi.fileName());
            return false;
        }
        const QString rel = QDir(srcCanonical).relativeFilePath(fi.absoluteFilePath());
        const QString targetPath = dst.filePath(rel);
        if (fi.isDir()) {
            if (!QDir().mkpath(targetPath)) {
                if (error)
                    *error = QCoreApplication::translate("fhmi", "无法创建协议插件子目录：%1").arg(rel);
                return false;
            }
        } else if (fi.isFile()) {
            const QString parent = QFileInfo(targetPath).absolutePath();
            if (!QDir().mkpath(parent)) {
                if (error)
                    *error = QCoreApplication::translate("fhmi", "无法创建协议插件子目录：%1").arg(rel);
                return false;
            }
            if (!QFile::copy(entryCanonical, targetPath)) {
                if (error)
                    *error = QCoreApplication::translate("fhmi", "无法复制协议插件文件：%1").arg(rel);
                return false;
            }
            QFile::setPermissions(targetPath, fi.permissions());
        }
    }
    return true;
}

QSet<QString> referencedSidecarPluginIds(const Project &project)
{
    QSet<QString> ids;
    const auto addId = [&ids](const QString &raw) {
        const QString trimmed = raw.trimmed();
        if (!trimmed.isEmpty())
            ids.insert(trimmed);
    };
    visitWidgets(project.widgets, [&](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("PluginConfigCard"))
            addId(props.value(QStringLiteral("pluginId")).toString());
        const QJsonObject binding = widget.value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin)
            addId(binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString());
        if (props.value(QStringLiteral("commandMode")).toString() == ParseMode::Plugin)
            addId(props.value(QStringLiteral("pluginCommand")).toObject().value(QStringLiteral("pluginId")).toString());
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin)
                    addId(curve.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString());
            }
        }
        return true;
    });
    for (const QJsonValue &entry : project.logic.value(QStringLiteral("points")).toArray()) {
        const QJsonObject binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin)
            addId(binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString());
    }
    return ids;
}

bool preserveProjectLocalSidecarPlugins(const Project &project, const QString &oldResourceAnchorDir, const QDir &oldBase,
                                        const QDir &newBase, QStringList *createdDirs, bool *createdPluginsRootDir,
                                        QString *error)
{
    const QSet<QString> requiredIds = referencedSidecarPluginIds(project);
    if (requiredIds.isEmpty())
        return true;

    QHash<QString, SidecarPluginInfo> pluginsToCopy;
    if (!oldResourceAnchorDir.trimmed().isEmpty()) {
        const QDir oldPluginDir(oldBase.filePath(QStringLiteral("plugins")));
        if (oldPluginDir.exists()) {
            const QFileInfoList entries =
                oldPluginDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
            for (const QFileInfo &entry : entries) {
                SidecarPluginInfo info;
                if (SidecarPluginRegistry::validatePluginDir(entry.absoluteFilePath(), QStringLiteral("project"), &info,
                                                             nullptr) &&
                    requiredIds.contains(info.pluginId)) {
                    pluginsToCopy.insert(info.pluginId, std::move(info));
                }
            }
        }
    }

    QStringList sortedIds(requiredIds.cbegin(), requiredIds.cend());
    sortedIds.sort();
    const auto &registry = SidecarPluginRegistry::instance();
    for (const QString &pluginId : std::as_const(sortedIds)) {
        if (pluginsToCopy.contains(pluginId))
            continue;
        const auto info = registry.findPlugin(pluginId);
        if (info && info->sourceTier == QLatin1String("project")) {
            SidecarPluginInfo validated;
            QString valErr;
            if (info->pluginDir.isEmpty() ||
                !SidecarPluginRegistry::validatePluginDir(info->pluginDir, QStringLiteral("project"), &validated,
                                                          &valErr) ||
                validated.pluginId != pluginId) {
                if (error) {
                    *error = QCoreApplication::translate("fhmi", "无法读取工程协议插件 %1：%2")
                                 .arg(pluginId, valErr.isEmpty()
                                                    ? QCoreApplication::translate("fhmi", "目录不存在或校验失败")
                                                    : valErr);
                }
                return false;
            }
            pluginsToCopy.insert(pluginId, std::move(validated));
        }
    }
    if (pluginsToCopy.isEmpty())
        return true;

    const QString destPluginsRootPath = newBase.filePath(QStringLiteral("plugins"));
    const QFileInfo destRootFi(destPluginsRootPath);
    if (isSymLinkOrJunction(destRootFi)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "目标位置协议插件目录不允许为符号链接：%1")
                         .arg(QDir::toNativeSeparators(destPluginsRootPath));
        return false;
    }
    const QDir destPluginsRoot(destPluginsRootPath);
    QHash<QString, SidecarPluginInfo> existingDestPlugins;
    if (destPluginsRoot.exists()) {
        const QFileInfoList entries =
            destPluginsRoot.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
        for (const QFileInfo &entry : entries) {
            if (isSymLinkOrJunction(entry))
                continue;
            SidecarPluginInfo info;
            if (SidecarPluginRegistry::validatePluginDir(entry.absoluteFilePath(), QStringLiteral("project"), &info,
                                                         nullptr) &&
                requiredIds.contains(info.pluginId)) {
                existingDestPlugins.insert(info.pluginId, std::move(info));
            }
        }
    }

    QStringList missingDestIds;
    for (const QString &pluginId : std::as_const(sortedIds)) {
        if (!pluginsToCopy.contains(pluginId))
            continue;
        const QString destDirPath = destPluginsRoot.filePath(pluginId + QStringLiteral(".fhmiplugin"));
        const QFileInfo destFi(destDirPath);
        if (isSymLinkOrJunction(destFi)) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "目标位置已存在同名符号链接 %1，无法覆盖")
                             .arg(destFi.fileName());
            }
            return false;
        }
        if (existingDestPlugins.contains(pluginId)) {
            if (!arePluginDirectoriesIdentical(pluginsToCopy.value(pluginId).pluginDir,
                                               existingDestPlugins.value(pluginId).pluginDir)) {
                if (error) {
                    *error = QCoreApplication::translate("fhmi", "目标位置已存在内容不一致的协议插件 %1，请先清理目标目录")
                                 .arg(pluginId);
                }
                return false;
            }
            continue;
        }
        if (destFi.exists() || isSymLinkOrJunction(destFi)) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "目标位置已存在同名协议插件目录 %1，无法覆盖")
                             .arg(destFi.fileName());
            }
            return false;
        }
        missingDestIds.append(pluginId);
    }
    if (missingDestIds.isEmpty())
        return true;

    const bool hadDestRoot = destPluginsRoot.exists();
    if (!hadDestRoot && !QDir().mkpath(destPluginsRootPath)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法创建工程协议插件目录：%1").arg(destPluginsRootPath);
        return false;
    }
    if (createdPluginsRootDir && !hadDestRoot)
        *createdPluginsRootDir = true;

    for (const QString &pluginId : std::as_const(missingDestIds)) {
        const QString destDirPath = destPluginsRoot.filePath(pluginId + QStringLiteral(".fhmiplugin"));
        const QFileInfo destFi(destDirPath);
        if (destFi.exists() || isSymLinkOrJunction(destFi)) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "目标位置已存在同名协议插件目录 %1，无法覆盖")
                             .arg(destFi.fileName());
            }
            return false;
        }
        if (!copyPluginDirectoryStrictly(pluginsToCopy.value(pluginId).pluginDir, destDirPath, error)) {
            QDir(destDirPath).removeRecursively();
            return false;
        }
        if (createdDirs)
            createdDirs->append(destDirPath);
    }
    return true;
}

} // namespace

bool DesignerPage::saveTo(const QString &path)
{
    // Relative asset paths follow the project to its new folder. Rebase on the
    // staged copy first so a failed save never mutates the live session.
    const QDir oldBase(m_project.assetBaseDir());
    const QDir newBase(QFileInfo(path).absolutePath());
    const bool moved = oldBase.absolutePath() != newBase.absolutePath();
    Project project = snapshot();
    if (moved) {
        project.widgets = rebasedAssets(project.widgets, oldBase, newBase);
        project.icon = rebasedPath(project.icon, oldBase, newBase);
    }
    QString error;
    QStringList stagedPackFiles;
    bool createdPackDir = false;
    QStringList stagedPluginDirs;
    bool createdPluginsDir = false;
    bool rollbackStagedPacks = true;
    const auto packCleanup = qScopeGuard([&]() {
        if (!rollbackStagedPacks) {
            return;
        }
        for (const QString &f : std::as_const(stagedPackFiles)) {
            QFile::remove(f);
        }
        if (createdPackDir) {
            QDir().rmdir(newBase.filePath(QStringLiteral("widget-packs")));
        }
        for (const QString &d : std::as_const(stagedPluginDirs)) {
            QDir(d).removeRecursively();
        }
        if (createdPluginsDir) {
            QDir().rmdir(newBase.filePath(QStringLiteral("plugins")));
        }
    });
    const QString oldResourceAnchor = m_project.resourceAnchorDir();
    if (moved && !preserveProjectLocalWidgetPacks(project, oldResourceAnchor, oldBase, newBase, &stagedPackFiles,
                                                  &createdPackDir, &error)) {
        emit notify(tr("保存失败"), error, true);
        return false;
    }
    if (moved && !preserveProjectLocalSidecarPlugins(project, oldResourceAnchor, oldBase, newBase, &stagedPluginDirs,
                                                     &createdPluginsDir, &error)) {
        emit notify(tr("保存失败"), error, true);
        return false;
    }
    if (!project.saveForEditing(path, &error)) {
        emit notify(tr("保存失败"), error, true);
        return false;
    }
    rollbackStagedPacks = false;
    const auto savedPath = QFileInfo(path).absoluteFilePath();
    const bool pathChanged = savedPath != m_project.filePath;
    m_project.filePath = savedPath;
    m_project.setAssetBaseDir(QString());
    if (moved) {
        SidecarPluginRegistry::instance().discoverPluginsForProjectPath(savedPath);
        SvgWidgetPackRegistry::instance().discoverPacksForProjectPath(savedPath);
        m_project.icon = project.icon;
        for (CanvasItem *item : m_scene->allItems()) {
            const auto props = item->properties();
            const auto updated = rebasedAssetProperties(item->typeName(), props, oldBase, newBase);
            for (auto it = updated.begin(); it != updated.end(); ++it)
                if (it.value() != props.value(it.key()))
                    item->setPropertyValue(it.key(), it.value());
        }
    }
    m_scene->setAssetBaseDir(m_project.assetBaseDir());
    // The undo steps follow too, so undoing past the save still finds its assets.
    if (moved) {
        for (HistoryStep &step : m_history) {
            QJsonObject &state = step.project;
            state.insert(QStringLiteral("widgets"),
                         rebasedAssets(state.value(QStringLiteral("widgets")).toArray(), oldBase, newBase));
            const QString icon = rebasedPath(state.value(QStringLiteral("icon")).toString(), oldBase, newBase);
            if (!icon.isEmpty()) {
                state.insert(QStringLiteral("icon"), icon);
            }
        }
        const QList<CanvasItem *> selected = m_scene->selectedCanvasItems();
        m_properties->showItem(nullptr);
        if (selected.size() == 1) {
            m_properties->showItem(selected.first());
        }
    }
    m_history[m_historyIndex].project = project.toJson();
    m_savedIndex = m_historyIndex;
    m_lastMergeKey.clear();
    setModified(false);
    rememberProjectPath(m_project.filePath);
    if (pathChanged)
        emit projectChanged(true);
    else
        emit projectRevised();
    emit notify(tr("已保存"), QFileInfo(path).fileName(), false);
    const auto issues = collectProjectIssues(project);
    if (!issues.isEmpty())
        emit warning(tr("已保存工程，仍有 %1 项配置待完善").arg(issues.size()), issues.first().message);
    return true;
}

} // namespace fhmi
