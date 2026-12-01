#pragma once

#include "core/data_source.h"

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <functional>
#include <memory>
#include <optional>

class QJsonArray;
class QWidget;

namespace fhmi {

class Project;
struct CanDatabase;

struct CanSignalSource
{
    DataRoute route;
    QJsonObject properties;
    QString channelLabel;
};

struct CanSignalSelection
{
    QString connectionId;
    QString key;
    QString name;
    QString endpoint;
};

struct CanSignalEdit
{
    QString text;
    QHash<QString, QString> renamedKeys;
};

std::shared_ptr<const CanDatabase> designerCanDatabase(const Project *project, const QString &file,
                                                       QString *error = nullptr);
QList<CanSignalSource> designerCanSources(const QJsonArray &widgets, const DataRoute &route = {});
QString canSignalProblem(const Project *project, const QJsonArray &widgets, const QJsonObject &binding);
std::optional<CanSignalEdit> editCanSignals(const Project *project, const QJsonObject &properties, QWidget *parent,
                                           std::function<bool(const CanSignalEdit &, QWidget *)> approve);
std::optional<QJsonObject> editCanBitBinding(const Project *project, const QJsonObject &binding,
                                            const CanSignalSource &source, QWidget *parent);
std::optional<CanSignalSelection> chooseCanSignal(const Project *project, const QJsonArray &widgets,
                                                  const DataRoute &route, const QString &key, QWidget *parent,
                                                  bool onlyCurrentConnection = false);
std::optional<CanSignalSelection> chooseCanMessage(const Project *project, const QJsonArray &widgets,
                                                  const DataRoute &route, const QString &key, QWidget *parent,
                                                  bool onlyCurrentConnection = false);
std::optional<QString> editCanInitialMapping(const Project *project, const QJsonObject &card, QWidget *parent);
std::optional<QString> editCanReceiveFilter(const Project *project, const QJsonObject &card, QWidget *parent);
QList<CanSignalSelection> chooseCanSignals(const Project *project, const QJsonArray &widgets,
                                           const DataRoute &route, int capacity, QWidget *parent);

} // namespace fhmi
