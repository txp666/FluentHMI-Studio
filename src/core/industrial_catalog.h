#pragma once

#include "core/widget_meta.h"
#include <QtCore/QJsonArray>
#include <QtCore/QStringView>
#include <QtCore/QVariant>

#include <optional>

namespace fhmi {
// Shared offline catalog and SVG templates are embedded in every player and designer build.
const QJsonArray &industrialCatalog();
QJsonObject industrialDefinition(const QString &type);
WidgetMeta buildIndustrialWidgetMeta(const QJsonObject &definition);
QList<WidgetMeta> industrialWidgets();
bool isIndustrialCategory(WidgetCategory category);
bool usesIndustrialPointInputs(QStringView typeName, const QJsonObject &properties);

struct IndustrialStateMapHit
{
    int state = -1; // 0..K-1 valid visual pose, or -1 explicit fault ("数据异常")
    QString label;  // Optional custom display text override
    QString color;  // Optional #RRGGBB active color override
};

struct IndustrialCapabilities
{
    QString mode;   // "number", "state", "bits", "flags", "byte", "word", "encoder", "cells", "supply", "timing"
    QString motion; // "none", "run", "signed", "compressor"
    bool structuredInput = false;
    bool scale = false;
    bool numericReadout = false;
    bool supportsStateMap = false; // Discrete state widgets (mode=="state" or Motor[运行位]/Cylinder[端位状态])
    bool supportsBitAdapt = false; // mode in {"flags", "bits", "byte"}
    bool rotatable = false;        // SVG-text-free P&ID / mechanical widgets
    bool switchgearColors = false; // Switchgear / fluid status color convention widgets
    bool hasMediumColor = false;   // Pipe / tank / silo / coolant medium color widgets
    bool animatable = false;       // Widgets with motion animation
    bool blinkable = false;        // Signaling widgets supporting active blink
    QStringList states;            // Localized names indexed by the received state code.
    QStringList flags;             // Localized flag names indexed by bit 0..N-1.
    QString clearLabel;            // Localized zero-flags label.
    int bitWidth = 0;              // Bit width for flags/bits/byte widgets.
    int sampleMaximum = -1;        // Non-negative for a bounded unsigned integer sample.
    double sampleDefault = 0;
    QString inputExample;          // A complete JSON message for composite bindings.
    QString contractSummary;       // Localized human-readable input contract summary.
};

IndustrialCapabilities industrialCapabilities(const QString &type, QStringView feedbackMode = {});
bool industrialLimitsValid(double low, double high);

std::optional<IndustrialStateMapHit> evaluateIndustrialStateMap(const QJsonArray &rules, const QVariant &raw,
                                                                int maxState);
QString validateIndustrialStateMap(const QJsonValue &rules, int maxState);
std::optional<int> decodeIndustrialBitValue(const QVariant &raw, int bitWidth, int bitOffset, bool maskHighBits,
                                            bool activeLow);
int sevenSegmentPatternForDigit(int digit, bool decimalPoint = false);
} // namespace fhmi
