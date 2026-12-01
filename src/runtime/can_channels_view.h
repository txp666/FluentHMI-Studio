#pragma once

#include "core/can_channels.h"

#include <functional>

class QFormLayout;

namespace fhmi {

class AppDialog;
class CanConfigCardWidget;

AppDialog *openCanChannelsDialog(CanConfigCardWidget *card);
QString canChannelRateText(const CanSettings &settings);

enum class CanChannelEditMode { Runtime, Project };

// Adds controls to the supplied form. The reader is valid for the lifetime of the form.
std::function<CanChannelTarget()> addCanChannelFields(QFormLayout *form, const CanSettings &settings,
                                                    const CanChannelTarget &target, CanChannelEditMode mode,
                                                    const QList<CanChannel> &detectedChannels = {},
                                                    const QString &assetBaseDir = {});

} // namespace fhmi
