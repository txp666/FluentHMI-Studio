#pragma once

#include "core/opcua.h"
#include "core/project.h"
#include "runtime/app_dialog.h"

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>

class QTreeWidgetItem;
class QWidget;

namespace FluentQt {
class CaptionLabel;
class CheckBox;
class ComboBox;
class EditableComboBox;
class LineEdit;
class PasswordLineEdit;
class PrimaryPushButton;
class PushButton;
class TableWidget;
class TreeWidget;
} // namespace FluentQt

namespace fhmi {

class OpcUaBrowserDialog : public AppDialog
{
    Q_OBJECT
  public:
    enum class Mode
    {
        BatchImportPoints,
        PickSingleNode,
    };

    struct PickedNode
    {
        QString sourceCardId;
        OpcUa::Point point;
        QString suggestedName;
    };

    explicit OpcUaBrowserDialog(const Project &project, Mode mode, QWidget *parent = nullptr,
                                const QString &preferredCardId = {});
    ~OpcUaBrowserDialog() override;

    void setPkiDirForTest(const QString &dir);

    // For BatchImportPoints mode: ready-to-append logic.points entries (with unique names & optional group).
    QList<QJsonObject> selectedPointObjects() const;
    // Target group name selected by user (may be empty).
    QString selectedGroup() const;
    // For PickSingleNode mode.
    std::optional<PickedNode> pickedNode() const;

    // Trigger browse programmatically (also used by UI tests).
    void connectAndBrowse();

  private:
    struct CardEntry
    {
        QString id;
        QString title;
        OpcUa::Config config;
    };

    struct CheckedVariable
    {
        OpcUa::BrowseNode node;
        QString customName;
    };

    void buildUi();
    void loadProjectCards(const QString &preferredCardId);
    void applySelectedCard();
    void resetBrowseState();
    void updateAuthFieldsVisibility();
    QString selectedCardId() const;
    OpcUa::Config currentConfig() const;

    void browseNode(QTreeWidgetItem *item, bool refreshVariablesOnFinish);
    void onTreeItemExpanded(QTreeWidgetItem *item);
    void onTreeItemActivated(QTreeWidgetItem *item);
    void populateVariablesForItem(QTreeWidgetItem *item);
    void applyVariableFilter();
    void setVisibleRowsChecked(bool checked);
    void clearAllSelections();
    void updateActionState();
    void updateCustomEndpointStatusHint();

    Project m_project;
    Mode m_mode = Mode::BatchImportPoints;
    QString m_pkiDir;
    QList<CardEntry> m_cards;
    bool m_hasAppliedCard = false;
    QString m_lastAppliedCardKey;

    quint64 m_browseGen = 0;
    quint64 m_nextItemToken = 0;
    QHash<quint64, QTreeWidgetItem *> m_itemsByToken;
    QHash<QString, OpcUa::BrowseNode> m_nodeById;
    QHash<QString, QList<OpcUa::BrowseNode>> m_childrenByParentId;
    QList<OpcUa::BrowseNode> m_currentVars;

    QHash<QString, CheckedVariable> m_checkedVars;
    QStringList m_checkedOrder;
    QHash<QString, QString> m_editedNames;

    FluentQt::ComboBox *m_cardCombo = nullptr;
    FluentQt::LineEdit *m_endpointEdit = nullptr;
    FluentQt::ComboBox *m_securityCombo = nullptr;
    FluentQt::ComboBox *m_authCombo = nullptr;
    QWidget *m_credentialsWidget = nullptr;
    FluentQt::LineEdit *m_usernameEdit = nullptr;
    FluentQt::PasswordLineEdit *m_passwordEdit = nullptr;
    FluentQt::CheckBox *m_trustCertCheck = nullptr;
    FluentQt::PrimaryPushButton *m_connectButton = nullptr;
    FluentQt::CaptionLabel *m_statusLabel = nullptr;

    FluentQt::TreeWidget *m_tree = nullptr;
    FluentQt::TableWidget *m_table = nullptr;
    FluentQt::LineEdit *m_searchEdit = nullptr;
    FluentQt::PushButton *m_selectAllButton = nullptr;
    FluentQt::PushButton *m_clearSelectionButton = nullptr;
    FluentQt::EditableComboBox *m_groupCombo = nullptr;
    FluentQt::CaptionLabel *m_summaryLabel = nullptr;
};

} // namespace fhmi
