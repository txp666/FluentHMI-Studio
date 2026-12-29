#include "designer/design_scene.h"
#include "core/chart_limits.h"
#include "runtime/widgets/industrial_widget.h"

#include "comm/modbus_slave.h"
#include "core/bit_profile.h"
#include "core/command_encoder.h"
#include "core/project_logic.h"
#include "core/protocol_parser.h"
#include "designer/canvas_item.h"
#include "runtime/widgets/data_widgets.h"
#include "runtime/widgets/digital_timing_widget.h"
#include "runtime/widgets/display_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QMimeData>
#include <QtCore/QSet>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsSceneDragDropEvent>
#include <QtWidgets/QGraphicsSceneMouseEvent>

#include <algorithm>
#include <functional>
#include <numeric>

namespace fhmi {

namespace {

void applyBitProfiles(CanvasItem *item, const QJsonObject &profiles)
{
    const QString key = QStringLiteral("bitProfile");
    if (!item->meta().prop(key))
        return;
    if (auto *timing = dynamic_cast<DigitalTimingChartWidget *>(item->widget()))
        timing->setBitProfiles(profiles);
    else if (auto *widget = dynamic_cast<IndustrialWidget *>(item->widget()))
        widget->setBitProfiles(profiles);
    const int maximum = (1 << bitProfileWidth(profiles, item->propertyValue(key).toString())) - 1;
    const QString value = QStringLiteral("value");
    if (item->propertyValue(value).toInt() > maximum)
        item->setPropertyValue(value, maximum);
}

// The usual id for a new widget: the type with a lower-case initial and the first free number.
QString freeId(const QString &typeName, const QSet<QString> &used)
{
    QString base = typeName;
    base[0] = base.at(0).toLower();
    for (int n = 1;; ++n) {
        const QString candidate = QStringLiteral("%1%2").arg(base).arg(n);
        if (!used.contains(candidate)) {
            return candidate;
        }
    }
}

QPointF siblingPosition(const QRectF &bounds, const QSizeF &size, const QPointF &preferred,
                        const QList<QRectF> &occupied, qreal spacing)
{
    const qreal lastX = std::max(bounds.left(), bounds.right() - size.width());
    const qreal lastY = std::max(bounds.top(), bounds.bottom() - size.height());
    const qreal firstX = std::clamp(preferred.x(), bounds.left(), lastX);
    const qreal firstY = std::max(preferred.y(), bounds.top());
    QList<qreal> columns{firstX, bounds.left(), lastX};
    for (const auto &rect : occupied)
        columns.append(rect.right() + spacing);

    for (const qreal x : columns) {
        for (const qreal y : {firstY, bounds.top()}) {
            QRectF candidate(QPointF(x, y), size);
            while (bounds.contains(candidate)) {
                const auto overlap = std::find_if(occupied.cbegin(), occupied.cend(), [&candidate](const QRectF &rect) {
                    return candidate.intersects(rect);
                });
                if (overlap == occupied.cend())
                    return candidate.topLeft();
                candidate.moveTop(overlap->bottom() + spacing);
            }
        }
    }
    return {firstX, std::min(firstY, lastY)};
}

// Relative image paths made absolute, so the widgets still find their images in another project.
QJsonObject withAbsoluteImages(QJsonObject widget, const QDir &base)
{
    QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
    const QString image = props.value(QStringLiteral("imagePath")).toString();
    if (!image.isEmpty() && QDir::isRelativePath(image)) {
        props.insert(QStringLiteral("imagePath"), QDir::cleanPath(base.absoluteFilePath(image)));
        widget.insert(QStringLiteral("properties"), props);
    }
    QJsonArray children = widget.value(QStringLiteral("children")).toArray();
    if (!children.isEmpty()) {
        for (qsizetype i = 0; i < children.size(); ++i) {
            children[i] = withAbsoluteImages(children.at(i).toObject(), base);
        }
        widget.insert(QStringLiteral("children"), children);
    }
    return widget;
}

void collectIds(const QJsonArray &widgets, QSet<QString> *ids)
{
    for (const QJsonValue &value : widgets) {
        const QJsonObject widget = value.toObject();
        ids->insert(widget.value(QStringLiteral("id")).toString());
        collectIds(widget.value(QStringLiteral("children")).toArray(), ids);
    }
}

// Gives a widget whose id the project already has (or that has none) a new one, children too.
QJsonObject withFreeIds(QJsonObject widget, const QSet<QString> &taken, QSet<QString> *used, QHash<QString,QString> *remap)
{
    const QString id = widget.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || taken.contains(id)) {
        const QString fresh = freeId(widget.value(QStringLiteral("type")).toString(), *used);
        used->insert(fresh);
        widget.insert(QStringLiteral("id"), fresh);
        if(!id.isEmpty())remap->insert(id,fresh);
    }
    QJsonArray children = widget.value(QStringLiteral("children")).toArray();
    if (!children.isEmpty()) {
        for (qsizetype i = 0; i < children.size(); ++i) {
            children[i] = withFreeIds(children.at(i).toObject(), taken, used,remap);
        }
        widget.insert(QStringLiteral("children"), children);
    }
    return widget;
}

QJsonObject remapWidgetReferences(QJsonObject widget, const QHash<QString, QString> &ids)
{
    auto binding=widget.value(QStringLiteral("binding")).toObject();
    const QString source=binding.value(QStringLiteral("sourceCardId")).toString();
    if(ids.contains(source)){binding.insert(QStringLiteral("sourceCardId"),ids.value(source));widget.insert(QStringLiteral("binding"),binding);}
    auto props=widget.value(QStringLiteral("properties")).toObject();
    const auto remap = [&](const QString &key) {
        const auto replacement = ids.constFind(props.value(key).toString());
        if (replacement != ids.cend())
            props.insert(key, replacement.value());
    };
    remap(QStringLiteral("sourceCardId"));
    remap(QStringLiteral("commandTargetId"));
    const auto type = widget.value(QStringLiteral("type")).toString();
    const int series = isTimingChart(type) ? MaxTimingChannels : type == u"RealtimeChart" ? MaxRealtimeCurves : 0;
    for (int index = 0; index < series; ++index)
        remap(QStringLiteral("_curve_%1_sourceCardId").arg(index));
    CommandEncoder::mapInputIds(props, [&](const QString &id) {
        const auto replacement = ids.constFind(widgetIdForInput(id));
        return pointNameForInput(id).isEmpty() && replacement != ids.cend() ? widgetInputId(*replacement) : id;
    });
    widget.insert(QStringLiteral("properties"),props);
    auto children=widget.value(QStringLiteral("children")).toArray();
    for(int i=0;i<children.size();++i)children[i]=remapWidgetReferences(children.at(i).toObject(),ids);
    if(!children.isEmpty())widget.insert(QStringLiteral("children"),children);
    return widget;
}

QString firstMissingWidgetType(const QJsonObject &widget)
{
    const QString type = widget.value(QStringLiteral("type")).toString();
    if (!WidgetRegistry::instance().find(type)) {
        return type;
    }
    for (const QJsonValue &child : widget.value(QStringLiteral("children")).toArray()) {
        const QString missing = firstMissingWidgetType(child.toObject());
        if (!missing.isEmpty()) {
            return missing;
        }
    }
    return {};
}

} // namespace

DesignScene::DesignScene(QObject *parent) : QGraphicsScene(parent)
{
    setCanvasSize(m_canvasSize);
    connect(this, &DesignScene::modified, this, &DesignScene::refreshSlaveTables);
}

DesignScene::~DesignScene()
{
    blockSignals(true);
}

void DesignScene::setCanvasSize(const QSize &size)
{
    m_canvasSize = size;
    // A margin around the page leaves room to drag items past its edge.
    setSceneRect(QRectF(-40, -40, size.width() + 80, size.height() + 80));
    update();
}

void DesignScene::setGridSize(int size)
{
    m_gridSize = std::max(1, size);
    for (CanvasItem *item : topLevelItems())
        item->setGridSize(m_gridSize);
    update();
}

void DesignScene::setGridVisible(bool visible)
{
    m_gridVisible = visible;
    update();
}

void DesignScene::setAssetBaseDir(const QString &dir)
{
    m_assetBaseDir = dir;
    for (CanvasItem *item : topLevelItems()) {
        item->setAssetBaseDir(dir);
    }
    refreshSlaveTables();
}

void DesignScene::setProjectParser(const QString &parser)
{
    if (m_projectParser == parser)
        return;
    m_projectParser = parser;
    refreshSlaveTables();
}

void DesignScene::drawBackground(QPainter *painter, const QRectF &rect)
{
    const bool dark = isDarkTheme();
    painter->fillRect(rect, dark ? QColor(0x20, 0x20, 0x20) : QColor(0xe9, 0xec, 0xf0));
    const QRectF page(QPointF(0, 0), QSizeF(m_canvasSize));
    painter->fillRect(page, dark ? QColor(0x2b, 0x2b, 0x2b) : QColor(0xfb, 0xfb, 0xfb));
    if (m_gridVisible && m_gridSize >= 4) {
        const QRectF area = rect.intersected(page);
        const int step = m_gridSize < 8 ? m_gridSize * 2 : m_gridSize;
        painter->setPen(QPen(dark ? QColor(255, 255, 255, 28) : QColor(0, 0, 0, 30), 1));
        QVector<QPointF> dots;
        for (int x = int(std::floor(area.left() / step)) * step; x <= area.right(); x += step) {
            for (int y = int(std::floor(area.top() / step)) * step; y <= area.bottom(); y += step) {
                dots.append(QPointF(x, y));
            }
        }
        painter->drawPoints(dots.constData(), int(dots.size()));
    }
    painter->setPen(QPen(dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 40), 1));
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(page);
}

// ---------------------------------------------------------------------------
// Items
// ---------------------------------------------------------------------------

void DesignScene::setBitProfiles(const QJsonObject &profiles)
{
    m_bitProfiles = profiles;
    for (auto *item : allItems())
        applyBitProfiles(item, m_bitProfiles);
}

void DesignScene::adopt(CanvasItem *item)
{
    item->setGridSize(m_gridSize);
    item->widget()->setEnumTables(m_enumTables);
    applyBitProfiles(item, m_bitProfiles);
    connect(item, &CanvasItem::changed, this, [this](CanvasItem *changed, bool resized) {
        if (resized) {
            emit itemPropertiesChanged(changed);
            emit modified();
            return;
        }
        QList<CanvasItem *> moved = movableTopSelection();
        if (!moved.contains(changed) && (changed->flags() & QGraphicsItem::ItemIsMovable)) {
            moved.prepend(changed);
        }
        for (CanvasItem *entry : std::as_const(moved)) {
            CanvasItem *oldParent = entry->containerParent();
            reparentAfterMove(entry);
            if (oldParent && oldParent != entry->containerParent()) {
                oldParent->relayoutChildren();
            }
            if (entry->containerParent()) {
                entry->containerParent()->relayoutChildren();
            }
            emit itemPropertiesChanged(entry);
        }
        if (!moved.isEmpty()) {
            emit modified();
        }
    });
    connect(item, &CanvasItem::editorPageChanged, this, [this, item] { emit editorPageChanged(item); });
    for (CanvasItem *child : item->containerChildren()) {
        adopt(child);
    }
}

void DesignScene::setEnumTables(const QJsonObject &tables)
{
    if (m_enumTables == tables)
        return;
    m_enumTables = tables;
    for (auto *item : allItems())
        item->widget()->setEnumTables(tables);
}

QList<CanvasItem *> DesignScene::movableTopSelection() const
{
    const QList<CanvasItem *> selected = selectedCanvasItems();
    const QSet<const CanvasItem *> set(selected.begin(), selected.end());
    QList<CanvasItem *> out;
    for (CanvasItem *item : selected) {
        if (!(item->flags() & QGraphicsItem::ItemIsMovable)) {
            continue;
        }
        bool ancestorSelected = false;
        for (CanvasItem *parent = item->containerParent(); parent; parent = parent->containerParent()) {
            if (set.contains(parent) && (parent->flags() & QGraphicsItem::ItemIsMovable)) {
                ancestorSelected = true;
                break;
            }
        }
        if (!ancestorSelected) {
            out.append(item);
        }
    }
    return out;
}

bool DesignScene::loadWidgets(const QJsonArray &widgets, QString *error)
{
    QList<CanvasItem *> staged;
    for (const QJsonValue &value : widgets) {
        const QJsonObject obj = value.toObject();
        CanvasItem *item = CanvasItem::fromJson(obj, m_assetBaseDir);
        if (!item) {
            qDeleteAll(staged);
            if (error) {
                const QString missingType = firstMissingWidgetType(obj);
                *error = tr("无法创建控件: %1")
                             .arg(missingType.isEmpty() ? obj.value(QStringLiteral("type")).toString() : missingType);
            }
            return false;
        }
        staged.append(item);
    }
    clearAll();
    for (CanvasItem *item : std::as_const(staged)) {
        addItem(item);
        adopt(item);
    }
    refreshSlaveTables();
    return true;
}

void DesignScene::refreshSlaveTables()
{
    const QList<CanvasItem *> items = allItems();
    QList<const CanvasItem *> slaves;
    for (const CanvasItem *item : items) {
        const QString parser = LinkParser::effectiveType(item->propertyValue(QStringLiteral("defaultParser")).toString(),
                                                         m_projectParser);
        if (supportsRouteTransport(item->typeName(), RouteTransport::ModbusSlave) &&
            item->propertyValue(QStringLiteral("modbusRole")).toString() == ModbusRole::Slave &&
            LinkParser::supportsModbusSlave(parser)) {
            slaves.append(item);
        }
    }
    for (CanvasItem *item : items) {
        if (item->typeName() != QLatin1String("ModbusSlaveTable"))
            continue;
        auto *table = static_cast<ModbusSlaveTableWidget *>(item->widget());
        const auto route = table->receiveRoute();
        QList<const CanvasItem *> matched;
        for (const CanvasItem *slave : slaves) {
            if (route.endpoint.isEmpty() && route.acceptsConnection(slave->widgetId()))
                matched.append(slave);
        }
        if (matched.size() != 1) {
            table->showDesign(nullptr, matched.size() > 1);
            continue;
        }
        const CanvasItem *card = matched.first();
        auto props = card->meta().defaultProperties();
        const auto own = card->properties();
        for (auto it = own.begin(); it != own.end(); ++it)
            props.insert(it.key(), it.value());
        table->showDesign(&props);
    }
}

QJsonArray DesignScene::widgetsJson() const
{
    QJsonArray out;
    for (const CanvasItem *item : topLevelItems()) {
        out.append(item->toJson());
    }
    return out;
}

QList<CanvasItem *> DesignScene::topLevelItems() const
{
    QList<CanvasItem *> out;
    // items() is in descending stacking order; projects store bottom-most first.
    const QList<QGraphicsItem *> all = items(Qt::AscendingOrder);
    for (QGraphicsItem *item : all) {
        if (item->type() == CanvasItem::Type && !item->parentItem()) {
            out.append(static_cast<CanvasItem *>(item));
        }
    }
    return out;
}

QList<CanvasItem *> DesignScene::allItems() const
{
    QList<CanvasItem *> out;
    std::function<void(CanvasItem *)> walk = [&](CanvasItem *item) {
        out.append(item);
        for (CanvasItem *child : item->containerChildren()) {
            walk(child);
        }
    };
    for (CanvasItem *item : topLevelItems()) {
        walk(item);
    }
    return out;
}

QList<CanvasItem *> DesignScene::selectedCanvasItems() const
{
    QList<CanvasItem *> out;
    for (QGraphicsItem *item : selectedItems()) {
        if (item->type() == CanvasItem::Type) {
            out.append(static_cast<CanvasItem *>(item));
        }
    }
    return out;
}

CanvasItem *DesignScene::findItem(const QString &id) const
{
    for (CanvasItem *item : allItems()) {
        if (item->widgetId() == id) {
            return item;
        }
    }
    return nullptr;
}

void DesignScene::selectIds(const QStringList &ids)
{
    clearSelection();
    for (const QString &id : ids) {
        if (CanvasItem *item = findItem(id)) {
            item->setSelected(true);
        }
    }
}

QString DesignScene::uniqueId(const QString &typeName) const
{
    QSet<QString> used;
    for (const CanvasItem *item : allItems()) {
        used.insert(item->widgetId());
    }
    return freeId(typeName, used);
}

bool DesignScene::renameItem(CanvasItem *item, const QString &id, QString *error)
{
    const QString trimmed = id.trimmed();
    if (trimmed.isEmpty()) {
        *error = tr("控件 ID 不能为空");
        return false;
    }
    if (CanvasItem *other = findItem(trimmed); other && other != item) {
        *error = tr("控件 ID “%1” 已被使用").arg(trimmed);
        return false;
    }
    const QString previous=item->widgetId();
    item->setWidgetId(trimmed);
    for(auto *widget:allItems()) {
        const auto updated=remapWidgetReferences(widget->toJson(),{{previous,trimmed}});
        widget->setBinding(updated.value(QStringLiteral("binding")).toObject());
        const auto props=updated.value(QStringLiteral("properties")).toObject();
        for(auto it=props.begin();it!=props.end();++it)
            if(widget->propertyValue(it.key())!=it.value())widget->setPropertyValue(it.key(),it.value());
    }
    emit connectionRenamed(previous, trimmed);
    emit modified();
    return true;
}

CanvasItem *DesignScene::insertItem(const WidgetMeta &meta, const QJsonObject &properties, const QPointF &scenePos)
{
    auto *item = new CanvasItem(meta.typeName, properties, uniqueId(meta.typeName), m_assetBaseDir);
    item->setPos(scenePos);
    addItem(item);
    adopt(item);
    return item;
}

CanvasItem *DesignScene::createItem(const QString &typeName, const QPointF &scenePos)
{
    const WidgetMeta *meta = WidgetRegistry::instance().find(typeName);
    if (!meta) {
        return nullptr;
    }
    const qreal g = m_gridSize;
    const QPointF snapped(std::round(scenePos.x() / g) * g, std::round(scenePos.y() / g) * g);
    auto *item = insertItem(*meta, meta->newWidgetProperties(), snapped);
    if (CanvasItem *container = containerAt(scenePos, item)) {
        container->addChild(item);
    }
    clearSelection();
    item->setSelected(true);
    emit modified();
    return item;
}

CanvasItem *DesignScene::insertSibling(const CanvasItem &anchor, const QString &typeName, const QJsonObject &initialProperties)
{
    const WidgetMeta *meta = WidgetRegistry::instance().find(typeName);
    if (!meta)
        return nullptr;
    auto properties = meta->newWidgetProperties();
    for (auto it = initialProperties.constBegin(); it != initialProperties.constEnd(); ++it)
        properties.insert(it.key(), it.value());

    CanvasItem *container = anchor.containerParent();
    QPointF position = anchor.pos();
    if (!container || container->isFreeLayout()) {
        QRectF bounds(QPointF(), container ? container->size() : QSizeF(m_canvasSize));
        if (container)
            bounds.setTop(container->widget()->contentTop());
        QList<QRectF> occupied;
        for (const auto *sibling : container ? container->containerChildren() : topLevelItems()) {
            if (sibling->tabIndex() == anchor.tabIndex())
                occupied.append(QRectF(sibling->pos(), sibling->size()));
        }
        const QPointF preferred(anchor.x(), anchor.y() + anchor.size().height() + m_gridSize);
        position = siblingPosition(bounds, QSizeF(meta->defaultWidth, meta->defaultHeight), preferred, occupied, m_gridSize);
    }
    auto *item = insertItem(*meta, properties, container ? container->mapToScene(position) : position);
    if (container)
        container->addChild(item, anchor.tabIndex(), &position);
    return item;
}

void DesignScene::deleteSelected()
{
    QList<CanvasItem *> doomed = selectedCanvasItems();
    // Deleting a container deletes its children; skip those already covered.
    doomed.erase(std::remove_if(doomed.begin(), doomed.end(),
                                [&doomed](CanvasItem *item) {
                                    return std::any_of(doomed.begin(), doomed.end(), [item](CanvasItem *other) {
                                        return other != item && other->isAncestorOf(item);
                                    });
                                }),
                 doomed.end());
    if (doomed.isEmpty()) {
        return;
    }
    for (CanvasItem *item : std::as_const(doomed)) {
        if (item == m_dropTarget) {
            m_dropTarget = nullptr;
        }
        CanvasItem *parent = item->containerParent();
        delete item;
        if (parent) {
            parent->relayoutChildren();
        }
    }
    emit modified();
}

QJsonArray DesignScene::selectionJson() const
{
    QJsonArray out;
    const QList<CanvasItem *> selected = selectedCanvasItems();
    const QDir base(m_assetBaseDir);
    // In stacking order, so pasting keeps what covers what.
    for (CanvasItem *item : allItems()) {
        const bool inSelectedContainer = std::any_of(selected.begin(), selected.end(), [item](CanvasItem *other) {
            return other != item && other->isAncestorOf(item);
        });
        if (!item->isSelected() || inSelectedContainer) {
            continue;
        }
        QJsonObject widget = item->toJson();
        QJsonObject geometry = widget.value(QStringLiteral("geometry")).toObject();
        geometry.insert(QStringLiteral("x"), qRound(item->scenePos().x()));
        geometry.insert(QStringLiteral("y"), qRound(item->scenePos().y()));
        widget.insert(QStringLiteral("geometry"), geometry);
        widget.remove(QStringLiteral("tabIndex"));
        out.append(withAbsoluteImages(widget, base));
    }
    return out;
}

QList<CanvasItem *> DesignScene::paste(const QJsonArray &widgets, CanvasItem *container, int step)
{
    QSet<QString> taken;
    for (const CanvasItem *item : allItems()) {
        taken.insert(item->widgetId());
    }
    // Free ids are kept first, so a widget given a new id never takes one a later widget keeps.
    QSet<QString> used = taken;
    collectIds(widgets, &used);
    QList<QJsonObject> pasted;
    QHash<QString,QString> remap;
    QRectF bounds;
    for (const QJsonValue &value : widgets) {
        QJsonObject widget = withFreeIds(value.toObject(), taken, &used,&remap);
        widget.remove(QStringLiteral("tabIndex"));
        const WidgetMeta *meta = WidgetRegistry::instance().find(widget.value(QStringLiteral("type")).toString());
        if (!meta) {
            continue;
        }
        const QJsonObject geometry = widget.value(QStringLiteral("geometry")).toObject();
        const QRectF rect(geometry.value(QStringLiteral("x")).toDouble(0),
                          geometry.value(QStringLiteral("y")).toDouble(0),
                          geometry.value(QStringLiteral("w")).toDouble(meta->defaultWidth),
                          geometry.value(QStringLiteral("h")).toDouble(meta->defaultHeight));
        bounds = pasted.isEmpty() ? rect : bounds.united(rect);
        pasted.append(widget);
    }
    if (pasted.isEmpty()) {
        return {};
    }
    for(auto &widget:pasted)widget=remapWidgetReferences(widget,remap);
    const qreal shift = qreal(m_gridSize) * step;
    const QSizeF area = container ? container->size() : QSizeF(m_canvasSize);
    QPointF topLeft = container ? QPointF(shift, shift) : bounds.topLeft() + QPointF(shift, shift);
    if (bounds.width() <= area.width()) {
        topLeft.setX(std::clamp<qreal>(topLeft.x(), 0, area.width() - bounds.width()));
    }
    if (bounds.height() <= area.height()) {
        topLeft.setY(std::clamp<qreal>(topLeft.y(), 0, area.height() - bounds.height()));
    }
    const QPointF offset = topLeft - bounds.topLeft();

    QList<CanvasItem *> items;
    for (const QJsonObject &widget : std::as_const(pasted)) {
        CanvasItem *item = CanvasItem::fromJson(widget, m_assetBaseDir);
        if (!item) {
            continue;
        }
        const QPointF position = item->pos() + offset;
        addItem(item);
        adopt(item);
        if (container) {
            container->addChild(item, -1, &position);
        } else {
            item->setPos(position);
        }
        items.append(item);
    }
    clearSelection();
    for (CanvasItem *item : std::as_const(items)) {
        item->setSelected(true);
    }
    emit modified();
    return items;
}

void DesignScene::clearAll()
{
    m_dropTarget = nullptr;
    for (CanvasItem *item : topLevelItems()) {
        delete item;
    }
}

void DesignScene::align(Alignment alignment)
{
    const QList<CanvasItem *> items = movableTopSelection();
    if (items.size() < 2) {
        return;
    }
    // Scene coordinates, so items in different containers still line up.
    QList<QRectF> rects;
    for (const CanvasItem *item : items) {
        rects.append(QRectF(item->scenePos(), item->size()));
    }
    qreal left = rects.first().left(), right = rects.first().right();
    qreal top = rects.first().top(), bottom = rects.first().bottom();
    for (const QRectF &r : std::as_const(rects)) {
        left = std::min(left, r.left());
        right = std::max(right, r.right());
        top = std::min(top, r.top());
        bottom = std::max(bottom, r.bottom());
    }
    const auto moveTo = [](CanvasItem *item, const QPointF &scenePos) {
        item->setPos(item->parentItem() ? item->parentItem()->mapFromScene(scenePos) : scenePos);
    };
    QList<int> order(items.size());
    std::iota(order.begin(), order.end(), 0);
    switch (alignment) {
    case Alignment::Left:
        for (int i = 0; i < items.size(); ++i) {
            moveTo(items[i], QPointF(left, rects[i].top()));
        }
        break;
    case Alignment::Right:
        for (int i = 0; i < items.size(); ++i) {
            moveTo(items[i], QPointF(right - rects[i].width(), rects[i].top()));
        }
        break;
    case Alignment::Top:
        for (int i = 0; i < items.size(); ++i) {
            moveTo(items[i], QPointF(rects[i].left(), top));
        }
        break;
    case Alignment::Bottom:
        for (int i = 0; i < items.size(); ++i) {
            moveTo(items[i], QPointF(rects[i].left(), bottom - rects[i].height()));
        }
        break;
    case Alignment::HorizontalCenter:
        for (int i = 0; i < items.size(); ++i) {
            moveTo(items[i], QPointF((left + right - rects[i].width()) / 2, rects[i].top()));
        }
        break;
    case Alignment::VerticalCenter:
        for (int i = 0; i < items.size(); ++i) {
            moveTo(items[i], QPointF(rects[i].left(), (top + bottom - rects[i].height()) / 2));
        }
        break;
    case Alignment::DistributeHorizontally:
    case Alignment::DistributeVertically: {
        if (items.size() < 3) {
            return;
        }
        const bool horizontal = alignment == Alignment::DistributeHorizontally;
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return horizontal ? rects[a].left() < rects[b].left() : rects[a].top() < rects[b].top();
        });
        qreal total = 0;
        for (const QRectF &r : std::as_const(rects)) {
            total += horizontal ? r.width() : r.height();
        }
        const qreal span = horizontal ? right - left : bottom - top;
        const qreal gap = (span - total) / (items.size() - 1);
        qreal cursor = horizontal ? left : top;
        for (int index : std::as_const(order)) {
            const QRectF &r = rects[index];
            moveTo(items[index], horizontal ? QPointF(cursor, r.top()) : QPointF(r.left(), cursor));
            cursor += (horizontal ? r.width() : r.height()) + gap;
        }
        break;
    }
    }
    for (CanvasItem *item : items) {
        if (item->containerParent()) {
            item->containerParent()->relayoutChildren();
        }
    }
    emit modified();
}

// ---------------------------------------------------------------------------
// Containers and drag & drop
// ---------------------------------------------------------------------------

CanvasItem *DesignScene::containerAt(const QPointF &scenePos, const CanvasItem *exclude) const
{
    // items() at a point is topmost first, so the first container hit is the innermost.
    for (QGraphicsItem *hit : items(scenePos)) {
        if (hit->type() != CanvasItem::Type || !hit->isVisible()) {
            continue;
        }
        auto *item = static_cast<CanvasItem *>(hit);
        if (!item->isContainer() || item == exclude || (exclude && exclude->isAncestorOf(item))) {
            continue;
        }
        if (item->rect().contains(item->mapFromScene(scenePos))) {
            return item;
        }
    }
    return nullptr;
}

void DesignScene::highlightDropTarget(CanvasItem *target)
{
    if (m_dropTarget == target) {
        return;
    }
    if (m_dropTarget) {
        m_dropTarget->setDropHighlight(false);
    }
    m_dropTarget = target;
    if (m_dropTarget) {
        m_dropTarget->setDropHighlight(true);
    }
}

void DesignScene::reparentAfterMove(CanvasItem *item)
{
    highlightDropTarget(nullptr);
    if (!item || item->scene() != this) {
        return;
    }
    const QPointF center = item->mapToScene(item->rect().center());
    CanvasItem *target = containerAt(center, item);
    if (target == item->containerParent()) {
        return;
    }
    if (target) {
        target->addChild(item);
    } else if (CanvasItem *parent = item->containerParent()) {
        parent->removeChild(item);
    }
    item->snapToGrid();
}

void DesignScene::dragEnterEvent(QGraphicsSceneDragDropEvent *event)
{
    if (event->mimeData()->hasFormat(QLatin1String(WidgetMimeType))) {
        event->acceptProposedAction();
    } else {
        QGraphicsScene::dragEnterEvent(event);
    }
}

void DesignScene::dragMoveEvent(QGraphicsSceneDragDropEvent *event)
{
    if (event->mimeData()->hasFormat(QLatin1String(WidgetMimeType))) {
        highlightDropTarget(containerAt(event->scenePos()));
        event->acceptProposedAction();
    } else {
        QGraphicsScene::dragMoveEvent(event);
    }
}

void DesignScene::dragLeaveEvent(QGraphicsSceneDragDropEvent *event)
{
    highlightDropTarget(nullptr);
    QGraphicsScene::dragLeaveEvent(event);
}

void DesignScene::dropEvent(QGraphicsSceneDragDropEvent *event)
{
    highlightDropTarget(nullptr);
    if (!event->mimeData()->hasFormat(QLatin1String(WidgetMimeType))) {
        QGraphicsScene::dropEvent(event);
        return;
    }
    const QString type = QString::fromUtf8(event->mimeData()->data(QLatin1String(WidgetMimeType)));
    createItem(type, event->scenePos());
    event->acceptProposedAction();
}

void DesignScene::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        deleteSelected();
        event->accept();
        return;
    }
    // Arrow keys nudge the selection by one pixel, or a grid step with Shift.
    const int step = (event->modifiers() & Qt::ShiftModifier) ? m_gridSize : 1;
    QPointF delta;
    switch (event->key()) {
    case Qt::Key_Left:
        delta = QPointF(-step, 0);
        break;
    case Qt::Key_Right:
        delta = QPointF(step, 0);
        break;
    case Qt::Key_Up:
        delta = QPointF(0, -step);
        break;
    case Qt::Key_Down:
        delta = QPointF(0, step);
        break;
    default:
        QGraphicsScene::keyPressEvent(event);
        return;
    }
    const QList<CanvasItem *> items = movableTopSelection();
    QStringList ids;
    for (CanvasItem *item : items) {
        ids.append(item->widgetId());
        item->setPos(item->pos() + delta);
        emit itemPropertiesChanged(item);
    }
    if (!ids.isEmpty()) {
        ids.sort();
        emit modified(QStringLiteral("nudge:") + ids.join(QLatin1Char('\n')));
    }
    event->accept();
}

void DesignScene::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    QGraphicsScene::mouseReleaseEvent(event);
    highlightDropTarget(nullptr);
}

} // namespace fhmi
