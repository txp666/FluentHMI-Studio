#pragma once

#include "core/widget_pack.h"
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

class WidgetPackDialog : public AppDialog
{
    Q_OBJECT

  public:
    explicit WidgetPackDialog(const QString &projectFilePath = {}, const QJsonArray &projectWidgets = {},
                              QWidget *parent = nullptr);
    ~WidgetPackDialog() override = default;

    void refreshPacks(const QString &selectPackId = {});

  signals:
    void packsChanged();

  private:
    void importPack();
    void embedProjectPacks();
    void exportStarterTemplate();
    void removeSelectedPack();
    void updateSelectionDetails();
    void updateEmbedButtonState();
    QStringList referencedProjectPackIds() const;

    QString m_projectFilePath;
    QJsonArray m_projectWidgets;
    QList<WidgetPackInfo> m_packs;

    FluentQt::PrimaryPushButton *m_importButton = nullptr;
    FluentQt::PushButton *m_embedButton = nullptr;
    FluentQt::PushButton *m_templateButton = nullptr;
    FluentQt::PushButton *m_removeButton = nullptr;
    FluentQt::TableWidget *m_table = nullptr;
    FluentQt::StrongBodyLabel *m_detailTitle = nullptr;
    FluentQt::CaptionLabel *m_detailMeta = nullptr;
    FluentQt::TableWidget *m_widgetList = nullptr;
};

} // namespace fhmi
