#include "designer/widget_palette.h"

#include "core/i18n.h"
#include "core/widget_meta.h"
#include "core/widget_pack.h"
#include "designer/design_scene.h"
#include "runtime/hmi_widget.h"

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QHash>
#include <QtCore/QMimeData>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

namespace {

constexpr int TypeRole = Qt::UserRole + 1;
constexpr int CategoryRole = Qt::UserRole + 2;
constexpr int PackSearchRole = Qt::UserRole + 3;

class PaletteTree : public FluentQt::TreeWidget
{
  public:
    using FluentQt::TreeWidget::TreeWidget;

  protected:
    QStringList mimeTypes() const override { return {QLatin1String(WidgetMimeType)}; }

    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override
    {
        if (items.isEmpty() || items.first()->data(0, TypeRole).toString().isEmpty()) {
            return nullptr;
        }
        auto *mime = new QMimeData;
        mime->setData(QLatin1String(WidgetMimeType), items.first()->data(0, TypeRole).toString().toUtf8());
        return mime;
    }
};

QString localizedPackName(const WidgetPackInfo &info)
{
    if (language() == kLanguageEnglish && !info.nameEn.isEmpty()) {
        return info.nameEn;
    }
    return info.name.isEmpty() ? info.packId : info.name;
}

} // namespace

WidgetPalette::WidgetPalette(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 4, 4, 8);
    layout->setSpacing(6);
    m_search = new FluentQt::SearchLineEdit(this);
    m_search->setPlaceholderText(tr("搜索控件"));
    m_tree = new PaletteTree(this);
    m_tree->setHeaderHidden(true);
    m_tree->setDragEnabled(true);
    m_tree->setDragDropMode(QAbstractItemView::DragOnly);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setIndentation(12);
    m_tree->setIconSize(QSize(16, 16));

    populateTree();

    auto *packBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::Tiles),
                                                        tr("控件包管理..."), this);
    packBtn->setObjectName(QStringLiteral("manageWidgetPacksButton"));
    connect(packBtn, &QPushButton::clicked, this, &WidgetPalette::managePacksRequested);

    auto *pluginBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::DeveloperTools),
                                                          tr("协议插件..."), this);
    pluginBtn->setObjectName(QStringLiteral("manageSidecarPluginsButton"));
    connect(pluginBtn, &QPushButton::clicked, this, &WidgetPalette::managePluginsRequested);

    layout->addWidget(m_search);
    layout->addWidget(m_tree, 1);
    layout->addWidget(packBtn);
    layout->addWidget(pluginBtn);

    connect(m_search, &QLineEdit::textChanged, this, &WidgetPalette::filter);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        const QString type = item->data(0, TypeRole).toString();
        if (!type.isEmpty()) {
            emit widgetActivated(type);
        }
    });
}

void WidgetPalette::reload()
{
    populateTree();
    filter(m_search->text());
}

void WidgetPalette::populateTree()
{
    QHash<int, bool> expandedByCategory;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        if (QTreeWidgetItem *group = m_tree->topLevelItem(g)) {
            const QVariant catVar = group->data(0, CategoryRole);
            if (catVar.isValid()) {
                expandedByCategory.insert(catVar.toInt(), group->isExpanded());
            }
        }
    }

    m_tree->clear();

    const WidgetRegistry &registry = WidgetRegistry::instance();
    const SvgWidgetPackRegistry &packRegistry = SvgWidgetPackRegistry::instance();
    for (const WidgetCategory category : registry.categories()) {
        QList<const WidgetMeta *> entries;
        for (const WidgetMeta *meta : registry.byCategory(category)) {
            if (!meta || meta->missingPackPlaceholder || registry.isPlaceholder(meta->typeName)) {
                continue;
            }
            entries.append(meta);
        }
        if (entries.isEmpty()) {
            continue;
        }
        auto *group = new QTreeWidgetItem(m_tree, {categoryTitle(category)});
        group->setData(0, CategoryRole, static_cast<int>(category));
        group->setFlags(Qt::ItemIsEnabled);
        for (const WidgetMeta *meta : entries) {
            auto *item = new QTreeWidgetItem(group, {meta->localizedDisplayName()});
            item->setIcon(0, widgetIcon(meta->icon));
            item->setData(0, TypeRole, meta->typeName);
            QStringList extraSearch;
            if (!meta->displayName.isEmpty()) {
                extraSearch.append(meta->displayName);
            }
            if (!meta->displayNameEn.isEmpty()) {
                extraSearch.append(meta->displayNameEn);
            }
            if (isExtensionPackWidgetType(meta->typeName)) {
                const QString packId = packIdFromWidgetType(meta->typeName);
                if (const auto info = packRegistry.findPack(packId)) {
                    const QString packName = localizedPackName(*info);
                    item->setToolTip(0, QStringLiteral("%1 (%2 v%3)").arg(packName, info->packId, info->version));
                    extraSearch.append(packName);
                    extraSearch.append(info->packId);
                } else {
                    item->setToolTip(0, packId);
                    extraSearch.append(packId);
                }
            }
            if (!extraSearch.isEmpty()) {
                item->setData(0, PackSearchRole, extraSearch.join(QLatin1Char(' ')));
            }
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        }
        group->setExpanded(expandedByCategory.value(static_cast<int>(category), true));
    }
}

void WidgetPalette::filter(const QString &text)
{
    const QString needle = text.trimmed();
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        int visible = 0;
        for (int i = 0; i < group->childCount(); ++i) {
            QTreeWidgetItem *item = group->child(i);
            const auto type = item->data(0, TypeRole).toString();
            const auto packSearch = item->data(0, PackSearchRole).toString();
            const bool match = needle.isEmpty() || item->text(0).contains(needle, Qt::CaseInsensitive) ||
                               type.contains(needle, Qt::CaseInsensitive) ||
                               (!packSearch.isEmpty() && packSearch.contains(needle, Qt::CaseInsensitive)) ||
                               (type == u"ToggleSwitch" && (tr("自锁按钮").contains(needle, Qt::CaseInsensitive) ||
                                                           QStringLiteral("自锁按钮").contains(needle) || // i18n: value
                                                           QStringLiteral("latch").contains(needle, Qt::CaseInsensitive))) ||
                               (type == u"AdsConfigCard" &&
                                (QStringLiteral("TwinCAT").contains(needle, Qt::CaseInsensitive) ||
                                 QStringLiteral("Beckhoff").contains(needle, Qt::CaseInsensitive) ||
                                 QStringLiteral("AMS").contains(needle, Qt::CaseInsensitive)));
            item->setHidden(!match);
            visible += match ? 1 : 0;
        }
        group->setHidden(visible == 0);
    }
}

} // namespace fhmi
