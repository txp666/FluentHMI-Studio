#pragma once

#include "core/can_signal.h"
#include "core/command_encoder.h"
#include "core/isotp.h"
#include "core/widget_rules.h"

#include <QtCore/QMap>

class QJsonObject;
class QWidget;

namespace fhmi {

class CanvasItem;
class Project;

struct CommandInputSample
{
    CommandEncoder::InputValue input;
    std::optional<LineInputRules> rules = {};
};

using CommandInputSamples = QMap<QString, CommandInputSample>;

struct CanPreviewSource
{
    QString connectionId;
    std::optional<CanSignalSet> signalSet;
    QString error;
    QString initialState = {};
    QString transport = {};
    std::optional<IsoTp::Rules> isoTpRules = {};
    QString endpoint = {};
    std::optional<bool> fd = {};
};

struct BinaryFrameExample
{
    QByteArray bytes;
    CommandEncoder::BinaryFrameLayout layout;
    qsizetype applicationSize = 0; // CAN FD can add bus padding after assembly
    QString caption;
    QString valueSummary;
};

struct CommandTargetPreview
{
    DataRoute route;
    QString label;
    QString error;
    bool routeInvalid = false;
};

CommandTargetPreview previewCommandTarget(const QJsonObject &properties, const QString &type, const Project &project);
QString modbusSwitchWriteSummary(const QJsonObject &properties);
QString previewInputCommand(const QJsonObject &properties, const QList<CanPreviewSource> &canSources,
                            const CommandInputSamples &inputs, bool showInputValues = true,
                            BinaryFrameExample *example = nullptr, const QJsonObject &frameTemplates = {});
void openCommandPreview(const CanvasItem &item, const QList<CanPreviewSource> &canSources,
                        const CommandTargetPreview &destination, const CommandInputSamples &inputDefaults,
                        QWidget *parent, const QJsonObject &properties, const QJsonObject &frameTemplates,
                        const QJsonObject &enumTables = {});

} // namespace fhmi
