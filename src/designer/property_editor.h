#pragma once

#include "core/project.h"
#include "core/modbus_map.h"
#include "core/widget_meta.h"
#include "designer/project_edits.h"

#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QPointer>
#include <FluentQtWidgets/Widgets/ScrollArea.h>

#include <functional>

class QFormLayout;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace FluentQt {
class ComboBox;
class SpinBox;
} // namespace FluentQt

namespace fhmi {

class CanvasItem;
class DesignScene;
struct FrameSource;
struct ReceivedField;

// Edits the selected canvas item (ID, geometry, properties, data binding), or the
// project itself when nothing is selected.
class PropertyEditor : public FluentQt::ScrollArea
{
    Q_OBJECT

  public:
    explicit PropertyEditor(QWidget *parent = nullptr);
    ~PropertyEditor() override;

    void setScene(DesignScene *scene) { m_scene = scene; }
    void setProject(Project *project);
    void setRouteEdits(ProjectEdits edits) { m_routeEdits = std::move(edits); }
    void editProjectLogic();
    void applyProjectDraft(const Project &draft, bool syncSceneWidgets = true);
    void updateProjectLogicSummary();
    void refreshForm();
    void focusBindingField(const QString &field);
    void addDataPoint(QJsonObject binding, const QString &suggestedName, CanvasItem *boundItem = nullptr);
    void showItem(CanvasItem *item);
    void showBinding(CanvasItem *item)
    {
        m_bindingOnly = true;
        showItem(item);
    }
    CanvasItem *currentItem() const { return m_item; }
    // Reload the geometry fields after the item moved on the canvas.
    void refreshGeometry();

  signals:
    void workspaceRequested(const QString &tab, const QString &id);
    // A design change. Changes with the same key in a row (typing in one field, a spin box's arrows) are one
    // undo step; an empty key always starts a new one.
    void projectSettingsChanged(const QString &mergeKey);
    void modified(const QString &mergeKey);
    void message(const QString &title, const QString &content, bool error);

  private:
    class InteractionScope;
    enum class ReceiveTarget { Defaults, Connection, Binding, Curve, Observer };
    using Commit = std::function<void(const QJsonValue &)>;
    using ConfigRead = std::function<QJsonObject()>;
    // The edited config, and the key of the row that changed it.
    using ConfigWrite = std::function<void(const QJsonObject &, const QString &key)>;

    void rebuild();
    void editModbusConnection(const QString &preferred);
    void clearContent();
    void retireContent(QWidget *old);
    void scheduleRetireFlush();
    void flushRetiredContent();
    QFormLayout *addSection(const QString &title);
    void addRow(QFormLayout *form, const QString &key, const QString &label, QWidget *editor,
                const QString &helpKey = {});
    QWidget *createEditor(const PropDef &def, const QJsonValue &value, const Commit &commit);

    void buildProjectForm();
    void buildBitProfilesForm();
    // The project's icon beside its name: choose an image or go back to the default.
    QWidget *createIconButton(QWidget *nameField);
    void buildItemForm();
    void buildItemProperties();
    void addItemProperties(QFormLayout *form, const QList<const PropDef *> &properties);
    void addCanChannelsRow(QFormLayout *form, const PropDef &def);
    void editCanChannels();
    void commitCardRoutes(const QString &field, const QJsonArray &rows, const QJsonValue &expected);
    void editPropertyRows(const PropDef &def);
    void addS7Rows(QFormLayout *form, const PropDef &def);
    void addOpcUaRows(QFormLayout *form, const PropDef &def);
    void addMcRows(QFormLayout *form, const PropDef &def);
    void addScpiRows(QFormLayout *form, const PropDef &def);
    void addPluginRows(QFormLayout *form, const PropDef &def);
    void addAdsRows(QFormLayout *form, const PropDef &def);
    void updatePluginPointSuggestions(const QString &sourceCardId);
    void addPageRows(QFormLayout *form);
    void buildBindingForm(QFormLayout *form);
    void updateModbusMapPicker(const QJsonArray &widgets, const DataRoute &route, bool active);
    void selectModbusMapPoint(int index);
    void addCanBindingRow(QFormLayout *form, bool curve);
    void updateCanBindingRow(const QJsonObject &binding, bool curve);
    void showSendPreview();
    void editFrameTemplate();
    void editTransmitFormat();
    void updateDefaultFrameTemplate(const QJsonObject &previous);
    // The parserConfig rows, the same for the project's default frame format and a link card's
    // own; `prefix` keeps the card's row keys apart from its properties'. Every edit hands
    // `write` the whole config `read` returns, with that one key changed.
    void addFrameRows(QFormLayout *form, const QString &prefix, const ConfigRead &read, const ConfigWrite &write);
    void addReceivePreviewRow(QFormLayout *form, const QString &key);
    void addReceiveEditorRow(QFormLayout *form, const QString &key, ReceiveTarget target);
    void addReceiveTemplateRow(QFormLayout *form, const QString &key, ReceiveTarget target);
    void addTemplateChoiceRow(QFormLayout *form, const QString &key, const QString &label,
                              const std::function<void(const QString &)> &choose, const std::function<void()> &manage,
                              const std::function<void()> &chooseGroup = {});
    bool updateReceiveTemplateRow(const QString &key, ReceiveTarget target, bool active = true);
    bool updateTemplateFieldPicker(const QString &row, ReceiveTarget target, FluentQt::ComboBox *mode,
                                   const QString &parseMode, const QString &currentField);
    void manageFrameTemplates(const LinkParser::Format &seed, const QString &selected);
    void setReceiveTemplate(ReceiveTarget target, const QString &id);
    bool setReceiveTemplates(ReceiveTarget target, const QStringList &ids);
    FrameSource receiveSource(ReceiveTarget target) const;
    void bindReceiveField(ReceiveTarget target, const ReceivedField &field, const QString &sourceId);
    void openReceiveEditor(ReceiveTarget target, QWidget *anchor);
    void setFrameRowsVisible(const QString &prefix, const QString &mode);
    // The frame format a link card's rows show: its own, or the project's while its own is
    // empty and the modes match, as the card frames at run time.
    QJsonObject cardFrameConfig() const;

    // Where a property is stored: chart curve fields and tab page layouts live in
    // per-curve / per-page keys, exactly as PyQt UI Designer stores them.
    QString storageKey(const QString &name) const;
    QJsonValue itemValue(const PropDef &def) const;
    // `detail` tells apart edits of one property that are not one step (the rows of a card's frame format).
    void commitProperty(const QString &name, const QJsonValue &value, const QString &detail = QString());
    void commitBinding(const QString &field);
    void refreshNumericRows();
    void updateVisibility();
    void setRowVisible(const QString &key, bool visible);
    void setModbusReadFields(const QJsonObject &binding, const QString &bitRow, const QString &typeRow,
                             const QString &orderRow);
    void updateRouteEndpoint(const QString &connection, const QString &endpoint, bool active = true);

    QPointer<CanvasItem> m_item;
    DesignScene *m_scene = nullptr;
    Project *m_project = nullptr;
    ProjectEdits m_routeEdits;
    std::optional<ModbusMap> m_signalMap;
    QString m_signalMapPath;
    QDateTime m_signalMapModified;
    qint64 m_signalMapSize = -1;
    QPointer<QPushButton> m_projectLogicButton;
    QString m_bitProfileName = QStringLiteral("default");
    QWidget *m_content = nullptr;
    int m_interactionDepth = 0;
    bool m_retireFlushPending = false;
    QList<QPointer<QWidget>> m_retiredContent;
    QVBoxLayout *m_layout = nullptr;
    QHash<QString, QPair<QWidget *, QWidget *>> m_rows;
    QHash<QString, QToolButton *> m_helpButtons;
    QHash<QString, QWidget *> m_bindingEditors;
    FluentQt::SpinBox *m_geometry[4] = {};
    bool m_loading = false;
    bool m_bindingOnly = false;
};

} // namespace fhmi
