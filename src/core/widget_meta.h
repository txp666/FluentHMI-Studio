#pragma once

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QList>
#include <QtCore/QRecursiveMutex>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <deque>
#include <optional>

namespace fhmi {

enum class PropType
{
    String,
    Int,
    Float,
    Bool,
    Color,
    Enum,
    Text,    // multi-line string
    Command, // a command string sent to the device
    Object,  // a JSON object with a section of its own in the property editor, not one row
};

// The labels, display names and default texts here are Chinese source texts (QT_TR_NOOP): translate them where
// they are shown, with translated() from core/i18n.h. Enum options are .uidp values and never change; only their
// display is translated.
struct PropDef
{
    QString name;
    QString label;
    PropType type = PropType::String;
    QJsonValue defaultValue;
    QStringList options; // Enum only
    std::optional<double> minimum;
    std::optional<double> maximum;
    bool bindable = false;
    QString description; // for the widget reference, where a label alone does not explain it
    QString helpKey = {}; // UI-independent topic key, resolved by the shared field-help renderer
    QList<QPair<QString, QString>> columns = {}; // Key and label of each cell in an ordered property table.
    QString visibilityProperty = {};
    QList<QJsonValue> visibilityValues = {};
    bool invertVisibility = false;

    PropDef withHelp(const char *key) const
    {
        auto result = *this;
        result.helpKey = QLatin1String(key);
        return result;
    }

    PropDef visibleWhen(const char *property, QList<QJsonValue> values, bool inverted = false) const
    {
        auto result = *this;
        result.visibilityProperty = QLatin1String(property);
        result.visibilityValues = std::move(values);
        result.invertVisibility = inverted;
        return result;
    }
};

enum class WidgetCategory
{
    Basic,
    Layout,
    Display,
    Chart,
    Comm,
    IndustrialEquipment,
    IndustrialInstrument,
    AutomotiveElectronics,
    ElectronicsDiy,
    EmbeddedSystems,
};

// The category's title, translated.
QString categoryTitle(WidgetCategory category);

struct WidgetMeta
{
    QString typeName;
    QString displayName;
    QString displayNameEn;
    WidgetCategory category = WidgetCategory::Basic;
    QString icon; // a FluentIcon name or one of the palette's own, see widgetIcon(): "send", "button"
    int defaultWidth = 120;
    int defaultHeight = 40;
    QList<PropDef> properties;
    bool resizable = true;
    int minWidth = 30;
    int minHeight = 20;
    bool container = false;
    bool missingPackPlaceholder = false;

    // Display name in the current UI language (honors explicit displayNameEn for extension/industrial widgets).
    QString localizedDisplayName() const;
    // What a property missing from a file reads as: the same whatever the language.
    QJsonObject defaultProperties() const;
    // The properties of a widget added from the palette: the defaults, with its default texts (a button's 按钮,
    // a chart's title) in the interface language. They are all written to the file, so it opens the same anywhere.
    QJsonObject newWidgetProperties() const;
    const PropDef *prop(const QString &name) const;
    // The property a data binding writes into, or empty if the widget cannot be bound.
    QString bindProperty() const;
};

class WidgetRegistry
{
  public:
    static const WidgetRegistry &instance();
    static WidgetRegistry &mutableInstance();

    const WidgetMeta *find(const QString &typeName) const;
    QList<WidgetMeta> all() const;
    QList<WidgetMeta> builtinAll() const;
    QList<const WidgetMeta *> byCategory(WidgetCategory category) const;
    QList<WidgetCategory> categories() const;

    const WidgetMeta *registerOrUpdatePackWidget(const WidgetMeta &meta);
    const WidgetMeta *internMissingPackPlaceholder(const QString &typeName);
    void removePackWidgets(const QString &packId);
    void clearPackWidgets();
    bool isPlaceholder(const QString &typeName) const;

  private:
    WidgetRegistry();

    mutable QRecursiveMutex m_mutex;
    std::deque<WidgetMeta> m_storage;
    qsizetype m_builtinCount = 0;
    QHash<QString, qsizetype> m_indexByType;
    QSet<QString> m_activeTypes;
    QSet<QString> m_placeholderTypes;
};

struct WidgetValueRange
{
    double minimum;
    double maximum;
};

// The effective value range of a ranged control or a bounded state sample.
std::optional<WidgetValueRange> widgetValueRange(const WidgetMeta &meta, const QJsonObject &properties);

// Shared designer/runtime normalization: migrate omitted legacy settings and keep numeric ranges consistent.
// `changed` names the property the user just edited, so that endpoint wins.
QJsonObject normalizedWidgetProperties(const QString &typeName, QJsonObject properties,
                                      const QString &changed = QString());

// The action option shared by the inspector, project validation and the runtime.
QString commandActivationProperty(QStringView typeName);
bool widgetSendsCommands(QStringView typeName, const QJsonObject &properties);
bool widgetReadsStoredBinding(const WidgetMeta &meta, const QJsonObject &properties);

// Registered in builtin_widgets.cpp.
QList<WidgetMeta> builtinWidgets();

} // namespace fhmi
