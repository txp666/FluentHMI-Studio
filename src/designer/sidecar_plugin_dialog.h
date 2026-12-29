#pragma once

#include "core/sidecar_plugin.h"
#include "runtime/app_dialog.h"

#include <QtCore/QJsonArray>
#include <QtCore/QList>
#include <QtCore/QString>

namespace FluentQt {
class CaptionLabel;
class PrimaryPushButton;
class PushButton;
class StrongBodyLabel;
class TableWidget;
} // namespace FluentQt

namespace fhmi {

class SidecarPluginDialog : public AppDialog
{
    Q_OBJECT

  public:
    explicit SidecarPluginDialog(const QString &projectFilePath = {}, const QJsonArray &projectWidgets = {},
                                 QWidget *parent = nullptr);
    ~SidecarPluginDialog() override = default;

    void refreshPlugins(const QString &selectPluginId = {});

  signals:
    void pluginsChanged();
    void importPointsRequested(const QString &pluginId, const QString &cardId, const QList<SidecarPointDecl> &points);

  private:
    void importPluginDir();
    void createStarterTemplate();
    void importDeclaredPoints();
    void removeSelectedPlugin();
    void updateSelectionDetails();
    QList<QPair<QString, QString>> matchingPluginCards(const QString &pluginId) const;

    QString m_projectFilePath;
    QJsonArray m_projectWidgets;
    QList<SidecarPluginInfo> m_plugins;

    FluentQt::PrimaryPushButton *m_importButton = nullptr;
    FluentQt::PushButton *m_templateButton = nullptr;
    FluentQt::PushButton *m_importPointsButton = nullptr;
    FluentQt::PushButton *m_removeButton = nullptr;
    FluentQt::TableWidget *m_table = nullptr;
    FluentQt::StrongBodyLabel *m_detailTitle = nullptr;
    FluentQt::CaptionLabel *m_detailMeta = nullptr;
    FluentQt::CaptionLabel *m_detailEntry = nullptr;
    FluentQt::TableWidget *m_pointsTable = nullptr;
};

} // namespace fhmi
