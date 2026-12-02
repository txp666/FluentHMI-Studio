#include "studio/project_data_page.h"
#include "designer/project_logic_workspace.h"
#include "runtime/ui_helpers.h"
#include "studio/designer_page.h"
#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>
#include <QtCore/QEvent>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QStackedLayout>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
ProjectDataPage::ProjectDataPage(DesignerPage *designer, QWidget *parent) : QWidget(parent), m_designer(designer)
{
    m_layout = new QStackedLayout(this);
    const QPointer<DesignerPage> owner = m_designer;
    m_workspace = new ProjectLogicWorkspace({[owner] { return owner ? owner->snapshot() : Project{}; },
                                             [owner](const ProjectEdits::Mutation &mutation, const QString &key) {
                                                 if (owner)
                                                     owner->applyProjectEdit(mutation, key);
                                             }}, this);
    m_layout->addWidget(m_workspace);
    m_placeholder = new QWidget(this);
    auto *box = new QVBoxLayout(m_placeholder);
    box->setSpacing(0);
    box->addStretch();
    box->addWidget(new FluentQt::BodyLabel(tr("工程数据已在独立窗口中打开。"), m_placeholder), 0, Qt::AlignCenter);
    box->addSpacing(12);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(10);
    auto *show = new FluentQt::PushButton(tr("显示独立窗口"), m_placeholder);
    auto *back = new FluentQt::PushButton(tr("收回主窗口"), m_placeholder);
    show->setObjectName("showProjectLogicWindow");
    back->setObjectName("dockProjectLogicWindow");
    actions->addStretch();
    actions->addWidget(show);
    actions->addWidget(back);
    actions->addStretch();
    box->addLayout(actions);
    box->addStretch();
    m_layout->addWidget(m_placeholder);
    if (designer) {
        designer->shareProjectActions(this);
        connect(designer, &DesignerPage::projectRevised, m_workspace, &ProjectLogicWorkspace::refresh);
        connect(designer, &DesignerPage::finishProjectField, m_workspace, &ProjectLogicWorkspace::commitPendingField);
    }
    connect(show, &QPushButton::clicked, this, &ProjectDataPage::showFloating);
    connect(back, &QPushButton::clicked, this, &ProjectDataPage::dock);
    connect(m_workspace, &ProjectLogicWorkspace::floatRequested, this, [this] { m_floating ? dock() : detach(); });
    connect(m_workspace, &ProjectLogicWorkspace::canvasRequested, this, [this](const QString &id) {
        if (!m_designer)
            return;
        emit showDesignRequested();
        auto *main = m_designer->window();
        if (main->isMinimized())
            main->setWindowState(main->windowState() & ~Qt::WindowMinimized);
        main->raise();
        requestWindowActivation(main);
        m_designer->revealCanvasItem(id);
    });
}
ProjectDataPage::~ProjectDataPage() { shutdown(); }

void ProjectDataPage::open(const QString &tab, const QString &key)
{
    if (m_floating)
        showFloating();
    else
        emit showDataRequested();
    m_workspace->open(tab, key);
}
void ProjectDataPage::showFloating()
{
    if (!m_floating)
        return;
    m_floating->setWindowState(m_floating->windowState() & ~Qt::WindowMinimized);
    m_floating->show();
    m_floating->raise();
    requestWindowActivation(m_floating);
}
void ProjectDataPage::moveWorkspace(QWidget *host)
{
    // Reparenting can temporarily shrink scroll ranges before the new host is laid out.
    QList<QPair<QPointer<QScrollBar>, int>> positions;
    for (auto *bar : m_workspace->findChildren<QScrollBar *>())
        if (bar->value())
            positions.append({bar, bar->value()});
    if (m_designer)
        m_designer->endEditSequence();
    m_workspace->setParent(host);
    host->layout()->addWidget(m_workspace);
    if (host == this)
        m_layout->setCurrentWidget(m_workspace);
    m_workspace->show();
    host->layout()->activate();
    for (const auto &pos : positions)
        if (pos.first)
            pos.first->setValue(pos.second);
}
void ProjectDataPage::detach()
{
    if (!m_designer)
        return;
    if (m_floating) {
        showFloating();
        return;
    }
    m_floating = new FluentQt::FluentWidget(nullptr);
    m_floating->setObjectName("projectLogicFloatingWindow");
    m_floating->setWindowTitle(tr("工程数据"));
    m_floating->setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
    m_floating->setWindowIcon(window()->windowIcon());
    m_floating->setAttribute(Qt::WA_DeleteOnClose);
    m_floating->installEventFilter(this);
    auto *box = new QVBoxLayout(m_floating);
    box->setContentsMargins(6, m_floating->titleBar()->height() + 6, 6, 6);
    m_floating->resize(size().expandedTo(QSize(1060, 660)));
    m_designer->shareProjectActions(m_floating);
    m_layout->setCurrentWidget(m_placeholder);
    moveWorkspace(m_floating);
    m_floating->titleBar()->raise();
    m_workspace->setFloating(true);
    emit showDesignRequested();
    showFloating();
}
void ProjectDataPage::dock()
{
    if (m_floating)
        m_floating->close();
}
bool ProjectDataPage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_floating && event->type() == QEvent::Close) {
        auto *floating = m_floating.data();
        m_floating.clear();
        floating->removeEventFilter(this);
        moveWorkspace(this);
        m_workspace->setFloating(false);
        emit showDataRequested();
        if (window()->isMinimized())
            window()->setWindowState(window()->windowState() & ~Qt::WindowMinimized);
        window()->raise();
        requestWindowActivation(window());
    }
    return QWidget::eventFilter(watched, event);
}
void ProjectDataPage::shutdown()
{
    if (m_floating) {
        auto *floating = m_floating.data();
        m_floating.clear();
        floating->removeEventFilter(this);
        m_workspace->setParent(this);
        m_layout->addWidget(m_workspace);
        m_layout->setCurrentWidget(m_workspace);
        m_workspace->setFloating(false);
        delete floating;
    }
}
} // namespace fhmi
