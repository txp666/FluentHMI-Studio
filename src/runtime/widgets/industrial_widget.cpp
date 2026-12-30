#include "runtime/widgets/industrial_widget.h"
#include "runtime/ui_helpers.h"

#include "core/bit_profile.h"
#include "core/i18n.h"
#include "runtime/widgets/display_widgets.h"
#include <FluentQtWidgets/Theme.h>
#include <QtCore/QJsonArray>
#include <QtCore/QLocale>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace fhmi {
namespace {

constexpr qsizetype kMaxRenderedSvgBytes = 512 * 1024;

bool numericPayload(const QVariant &v)
{
    return v.typeId() == QMetaType::Double || v.typeId() == QMetaType::Float || v.typeId() == QMetaType::Int ||
           v.typeId() == QMetaType::UInt || v.typeId() == QMetaType::LongLong || v.typeId() == QMetaType::ULongLong;
}

QString compactRawText(const QVariant &v)
{
    if (v.typeId() == QMetaType::Bool)
        return v.toBool() ? QStringLiteral("1") : QStringLiteral("0");
    if (const auto number = bindingFloat(v)) {
        if (std::floor(*number) == *number && std::abs(*number) <= 9007199254740991.0)
            return QString::number(qint64(std::llround(*number)));
        return QString::number(*number, 'g', 8);
    }
    if (v.typeId() == QMetaType::QString)
        return v.toString().trimmed();
    return {};
}

QString replaceColorInGroup(QString svg, const QString &groupMarker, const QString &fromAttr, const QString &toAttr)
{
    const qsizetype start = svg.indexOf(groupMarker);
    if (start < 0)
        return svg;
    int depth = 0;
    qsizetype pos = start;
    qsizetype end = -1;
    while (pos < svg.size()) {
        const qsizetype nextOpen = svg.indexOf(QLatin1String("<g"), pos);
        const qsizetype nextClose = svg.indexOf(QLatin1String("</g>"), pos);
        if (nextClose < 0)
            break;
        if (nextOpen >= 0 && nextOpen < nextClose) {
            ++depth;
            pos = nextOpen + 2;
        } else {
            --depth;
            pos = nextClose + 4;
            if (depth <= 0) {
                end = pos;
                break;
            }
        }
    }
    if (end < 0)
        return svg;
    QString block = svg.mid(start, end - start);
    block.replace(fromAttr, toAttr);
    svg.replace(start, end - start, block);
    return svg;
}

} // namespace

IndustrialWidget::IndustrialWidget(const WidgetMeta &meta, QWidget *parent)
    : HmiWidget(meta, parent), m_definition(industrialDefinition(meta.typeName))
{
    m_timer.setInterval(40);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        updateAnimation();
        if (!m_timer.isActive()) {
            return;
        }
        const double elapsed = m_animationClock.restart() / 1000.0;
        const double rate = animationRate();
        if (rate != 0.0) {
            m_phase = std::fmod(m_phase + rate * elapsed, 1);
            if (m_phase < 0) {
                m_phase += 1;
            }
        }
        if (blinking()) {
            m_blinkPhase = std::fmod(m_blinkPhase + 2.0 * elapsed, 1.0);
        } else {
            m_blinkPhase = 0;
        }
        update();
    });
    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
            [this] { update(); });
    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::accentColorChanged, this,
            [this] { update(); });
}

QJsonObject IndustrialWidget::bitProfile() const
{
    return effectiveBitProfile(m_bitProfiles,
                               text("bitProfile").isEmpty() ? QStringLiteral("default") : text("bitProfile"));
}

void IndustrialWidget::setBitProfiles(const QJsonObject &profiles)
{
    m_bitProfiles = profiles;
    if (!isLive() && typeName() == QLatin1String("StatusWordPanel")) {
        setReading(prop("value").toVariant(), false);
        return;
    }
    const bool wasKnown = m_reading.has_value();
    validateReading();
    if (wasKnown && !m_reading)
        m_dataError = true;
    updateReadingDescription();
    update();
}

void IndustrialWidget::previewInput(const QVariant &value)
{
    setReading(value, true);
}

void IndustrialWidget::setReading(const QVariant &value, bool livePipeline)
{
    m_mappedLabel.clear();
    m_mappedColor.clear();
    m_rawCodeText.clear();
    m_invalidDetail.clear();
    m_sevenSegDigit.reset();

    const QString mode = m_definition.value(QStringLiteral("mode")).toString();
    const bool sevenSegHex = typeName() == QLatin1String("SevenSegmentDisplay") &&
                             text("segmentMode") == QStringLiteral("十六进制数字(0-F)"); // i18n: value

    if (livePipeline && m_capabilities.supportsStateMap) {
        const auto rules = prop("stateMap").toArray();
        if (!rules.isEmpty()) {
            m_rawCodeText = compactRawText(value);
            const auto hit = evaluateIndustrialStateMap(rules, value, m_capabilities.sampleMaximum);
            if (hit && hit->state >= 0) {
                m_reading = double(hit->state);
                m_mappedLabel = hit->label;
                m_mappedColor = hit->color;
                m_dataError = false;
            } else {
                m_reading.reset();
                m_invalidDetail = m_rawCodeText;
                m_dataError = true;
            }
            updateReadingDescription();
            updateAnimation();
            update();
            return;
        }
    }

    if (m_capabilities.supportsBitAdapt) {
        if (sevenSegHex) {
            const int bitOffset = livePipeline ? integer("bitOffset") : 0;
            const bool maskHigh = livePipeline && flag("maskHighBits");
            const auto decoded = decodeIndustrialBitValue(value, 4, bitOffset, maskHigh, false);
            if (decoded) {
                m_sevenSegDigit = *decoded;
                m_reading = double(sevenSegmentPatternForDigit(*decoded));
            } else {
                m_reading.reset();
                m_invalidDetail = compactRawText(value);
            }
            m_dataError = !m_reading;
            updateReadingDescription();
            updateAnimation();
            update();
            return;
        }
        if (livePipeline) {
            const int bitOffset = integer("bitOffset");
            const bool maskHigh = flag("maskHighBits");
            const bool activeLow = text("activeLevel") == QStringLiteral("低电平有效"); // i18n: value
            const auto decoded =
                decodeIndustrialBitValue(value, m_capabilities.bitWidth, bitOffset, maskHigh, activeLow);
            const bool inRange = decoded && *decoded >= 0 &&
                                 (m_capabilities.states.isEmpty() || *decoded < m_capabilities.states.size()) &&
                                 (m_capabilities.sampleMaximum < 0 || *decoded <= m_capabilities.sampleMaximum);
            if (inRange) {
                m_reading = double(*decoded);
            } else {
                m_reading.reset();
                m_invalidDetail = compactRawText(value);
            }
            m_dataError = !m_reading;
            updateReadingDescription();
            updateAnimation();
            update();
            return;
        }
    }

    m_reading = bindingFloat(value);
    if (m_capabilities.supportsStateMap && m_reading)
        m_rawCodeText = compactRawText(value);

    if (mode == QLatin1String("cells")) {
        m_cells.clear();
        m_reading.reset();
        const double unitScale =
            livePipeline && text("cellUnit") == QLatin1String("mV") ? 0.001 : 1.0;
        if (value.typeId() == QMetaType::QVariantList) {
            const auto cells = value.toList();
            bool valid = !cells.isEmpty();
            long double total = 0;
            for (const auto &cell : cells) {
                const auto number = bindingFloat(cell);
                if (!numericPayload(cell) || !number) {
                    valid = false;
                    break;
                }
                const double volts = *number * unitScale;
                m_cells.append(volts);
                total += volts;
            }
            if (valid)
                m_reading = double(total / cells.size());
            else
                m_cells.clear();
        }
    } else if (mode == QLatin1String("supply")) {
        m_supply.clear();
        m_reading.reset();
        if (value.typeId() == QMetaType::QVariantMap) {
            auto data = value.toMap();
            const auto voltage = bindingFloat(data.value(QStringLiteral("voltage"))),
                       current = bindingFloat(data.value(QStringLiteral("current")));
            const QString supplyMode = data.value(QStringLiteral("mode")).toString().trimmed().toUpper();
            if (numericPayload(data.value(QStringLiteral("voltage"))) &&
                numericPayload(data.value(QStringLiteral("current"))) && voltage && current &&
                (supplyMode == QLatin1String("CV") || supplyMode == QLatin1String("CC"))) {
                data.insert(QStringLiteral("mode"), supplyMode);
                m_supply = data;
                m_reading = *voltage;
            }
        }
    }
    const auto preValidate = m_reading;
    validateReading();
    if (preValidate && !m_reading)
        m_invalidDetail = compactRawText(value);
    m_dataError = !m_reading;
    updateReadingDescription();
    updateAnimation();
    update();
}

void IndustrialWidget::applyPointSupply(const DataPointSample &voltage, const DataPointSample &current,
                                        const std::optional<DataPointSample> &modeSample)
{
    m_invalidDetail.clear();
    const bool anyWaiting = voltage.quality == DataQuality::Waiting || current.quality == DataQuality::Waiting ||
                            (modeSample && modeSample->quality == DataQuality::Waiting);
    const auto isErrorQuality = [](DataQuality q) {
        return q == DataQuality::Invalid || q == DataQuality::ConversionFailed || q == DataQuality::Ambiguous ||
               q == DataQuality::ConfigurationError;
    };
    const bool anyError = isErrorQuality(voltage.quality) || isErrorQuality(current.quality) ||
                          (modeSample && isErrorQuality(modeSample->quality));
    const bool anyOld = voltage.quality == DataQuality::Old || current.quality == DataQuality::Old ||
                        (modeSample && modeSample->quality == DataQuality::Old);

    const auto v = bindingFloat(voltage.value);
    const auto c = bindingFloat(current.value);
    QString resolvedMode = QStringLiteral("CV");
    bool modeOk = true;
    if (modeSample) {
        const QString s = modeSample->value.toString().trimmed().toUpper();
        if (s == QLatin1String("CV") || s == QLatin1String("CC")) {
            resolvedMode = s;
        } else if (const auto num = bindingFloat(modeSample->value)) {
            const bool zeroIsCc = text("ccModeRule") == QStringLiteral("零为CC(恒流)"); // i18n: value
            const bool isCc = zeroIsCc ? (*num == 0.0) : (*num != 0.0);
            resolvedMode = isCc ? QStringLiteral("CC") : QStringLiteral("CV");
        } else if (modeSample->value.typeId() == QMetaType::Bool) {
            const bool zeroIsCc = text("ccModeRule") == QStringLiteral("零为CC(恒流)"); // i18n: value
            const bool isCc = zeroIsCc ? !modeSample->value.toBool() : modeSample->value.toBool();
            resolvedMode = isCc ? QStringLiteral("CC") : QStringLiteral("CV");
        } else if (modeSample->quality != DataQuality::Waiting) {
            modeOk = false;
        }
    }

    if (anyError) {
        const QString detail = !voltage.detail.isEmpty() ? voltage.detail
                             : !current.detail.isEmpty() ? current.detail
                             : modeSample ? modeSample->detail : QString();
        setBindingProblem(dataQualityText(DataQuality::ConversionFailed), detail);
        m_supply.clear();
        m_reading.reset();
        m_dataError = true;
        setBindingStatus(BindingStatus::Stale);
    } else if (anyWaiting && (!v || !c)) {
        setBindingProblem({}, {});
        m_supply.clear();
        m_reading.reset();
        m_dataError = false;
        setBindingStatus(BindingStatus::Waiting);
    } else if (v && c && modeOk) {
        m_supply = QVariantMap{{QStringLiteral("voltage"), *v},
                               {QStringLiteral("current"), *c},
                               {QStringLiteral("mode"), resolvedMode}};
        m_reading = *v;
        m_dataError = false;
        if (anyOld) {
            setBindingProblem(dataQualityText(DataQuality::Old), {});
            setBindingStatus(BindingStatus::Stale);
        } else {
            setBindingProblem({}, {});
            setBindingStatus(BindingStatus::Live);
        }
    } else {
        m_supply.clear();
        m_reading.reset();
        m_dataError = true;
    }
    updateReadingDescription();
    updateAnimation();
    update();
}

void IndustrialWidget::applyPointCells(const QList<DataPointSample> &samples)
{
    m_invalidDetail.clear();
    if (samples.isEmpty()) {
        m_cells.clear();
        m_reading.reset();
        m_dataError = false;
        setBindingStatus(BindingStatus::Waiting);
        updateReadingDescription();
        update();
        return;
    }
    const auto isErrorQuality = [](DataQuality q) {
        return q == DataQuality::Invalid || q == DataQuality::ConversionFailed || q == DataQuality::Ambiguous ||
               q == DataQuality::ConfigurationError;
    };
    const double unitScale = text("cellUnit") == QLatin1String("mV") ? 0.001 : 1.0;
    bool anyWaiting = false;
    bool anyOld = false;
    bool anyError = false;
    QString errorDetail;
    QList<double> values;
    values.reserve(samples.size());
    long double total = 0;
    for (const auto &s : samples) {
        if (isErrorQuality(s.quality)) {
            anyError = true;
            if (errorDetail.isEmpty())
                errorDetail = s.detail;
            break;
        }
        if (s.quality == DataQuality::Waiting) {
            anyWaiting = true;
            continue;
        }
        if (s.quality == DataQuality::Old)
            anyOld = true;
        const auto num = bindingFloat(s.value);
        if (!num) {
            anyError = true;
            break;
        }
        const double volts = *num * unitScale;
        values.append(volts);
        total += volts;
    }
    if (anyError) {
        setBindingProblem(dataQualityText(DataQuality::ConversionFailed), errorDetail);
        m_cells.clear();
        m_reading.reset();
        m_dataError = true;
        setBindingStatus(BindingStatus::Stale);
    } else if (anyWaiting) {
        setBindingProblem({}, {});
        m_cells.clear();
        m_reading.reset();
        m_dataError = false;
        setBindingStatus(BindingStatus::Waiting);
    } else {
        m_cells = std::move(values);
        m_reading = double(total / m_cells.size());
        m_dataError = false;
        if (anyOld) {
            setBindingProblem(dataQualityText(DataQuality::Old), {});
            setBindingStatus(BindingStatus::Stale);
        } else {
            setBindingProblem({}, {});
            setBindingStatus(BindingStatus::Live);
        }
    }
    updateReadingDescription();
    updateAnimation();
    update();
}

void IndustrialWidget::updateReadingDescription()
{
    const QString description = readingText();
    if (flag("showToolTip"))
        fluentToolTip(this, description);
    else
        setToolTip(QString());
    setAccessibleName(text("title"));
    setAccessibleDescription(description);
}

void IndustrialWidget::validateReading()
{
    if (!m_reading)
        return;
    const QString mode = m_definition.value(QStringLiteral("mode")).toString();
    const double reading = *m_reading;
    if (mode == QLatin1String("encoder")) {
        if (std::abs(reading) > 9007199254740991.0 || std::floor(reading) != reading)
            m_reading.reset();
        return;
    }
    int maximum = m_capabilities.sampleMaximum;
    if (mode == QLatin1String("word"))
        maximum = bitProfile().value(QStringLiteral("width")).toInt(8) == 16 ? 65535 : 255;
    if (maximum >= 0 && (reading < 0 || reading > maximum || std::floor(reading) != reading))
        m_reading.reset();
}

void IndustrialWidget::apply()
{
    m_capabilities = industrialCapabilities(typeName(), text("feedbackMode"));
    if (!isLive()) {
        setReading(m_capabilities.structuredInput ? m_definition.value(QStringLiteral("value")).toVariant()
                                                  : prop("value").toVariant(),
                   false);
    }
    const bool hadReading = m_reading.has_value();
    validateReading();
    if (hadReading && !m_reading) {
        m_dataError = true;
    }
    updateReadingDescription();
    updateAnimation();
    update();
}

void IndustrialWidget::bindingStatusChanged(BindingStatus status)
{
    if (status == BindingStatus::Stale)
        m_previousEncoder.reset();
    updateReadingDescription();
    updateAnimation();
    update();
}

void IndustrialWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    const bool boolean = value.typeId() == QMetaType::Bool;
    setReading(boolean && (typeName() == QLatin1String("RotaryEncoder") || typeName() == QLatin1String("StatusWordPanel"))
                   ? QVariant()
                   : value,
               true);
    if (typeName() == QLatin1String("RotaryEncoder")) {
        m_encoderDirection = m_reading && m_previousEncoder ? std::optional<int>(*m_reading > *m_previousEncoder   ? 1
                                                                                 : *m_reading < *m_previousEncoder ? -1
                                                                                                                   : 0)
                                                            : std::nullopt;
        m_previousEncoder = m_reading;
    }
    updateReadingDescription();
    update();
}

bool IndustrialWidget::active() const
{
    if (!m_reading) {
        return false;
    }
    if (typeName() == QLatin1String("Pump")) {
        return *m_reading == 1;
    }
    if (typeName() == QLatin1String("AirCompressor")) {
        return *m_reading == 1 || *m_reading == 3;
    }
    return *m_reading != 0;
}

double IndustrialWidget::encoderPulses() const
{
    const auto value = bindingFloat(prop("pulsesPerTurn").toVariant());
    return value && *value > 0 && *value <= 9007199254740991.0 && std::floor(*value) == *value ? *value : 1024;
}

double IndustrialWidget::magnitude() const
{
    const double scale = std::max(std::abs(real("minimum")), std::abs(real("maximum")));
    return m_reading && scale > 0 ? std::clamp(std::abs(*m_reading) / scale, 0.0, 1.0) : 0;
}

double IndustrialWidget::animationRate() const
{
    if (!active()) {
        return 0;
    }
    if (m_capabilities.animatable && !flag("animate")) {
        return 0;
    }
    if (typeName() == QLatin1String("Motor") && !m_capabilities.numericReadout) {
        return 0.55;
    }
    const auto motion = m_definition.value(QStringLiteral("motion")).toString();
    if (motion == QLatin1String("signed")) {
        return (*m_reading < 0 ? -1 : 1) * (0.15 + 0.75 * magnitude());
    }
    if (motion == QLatin1String("run")) {
        return 0.55;
    }
    if (motion == QLatin1String("compressor")) {
        return *m_reading == 3 ? 0.3 : 0.55;
    }
    return 0;
}

bool IndustrialWidget::moving() const { return animationRate() != 0; }

bool IndustrialWidget::blinking() const { return m_capabilities.blinkable && flag("blinkActive") && active(); }

void IndustrialWidget::updateAnimation()
{
    if (isVisible() && !visibleRegion().isEmpty() && isLive() && context()->isActive() &&
        bindingStatus() != BindingStatus::Stale && (moving() || blinking())) {
        if (!m_timer.isActive()) {
            m_animationClock.start();
            m_timer.start();
        }
    } else {
        m_timer.stop();
        m_blinkPhase = 0;
    }
}

void IndustrialWidget::onAttached()
{
    m_reading.reset();
    m_cells.clear();
    m_supply.clear();
    m_previousEncoder.reset();
    m_encoderDirection.reset();
    m_mappedLabel.clear();
    m_mappedColor.clear();
    m_rawCodeText.clear();
    m_invalidDetail.clear();
    m_sevenSegDigit.reset();
    setBitProfiles(context()->bitProfiles());
    live(connect(context(), &RuntimeContext::bitProfilesChanged, this,
                 [this] { setBitProfiles(context()->bitProfiles()); }));
    m_dataError = false;
    updateReadingDescription();
    live(connect(context(), &RuntimeContext::activeChanged, this, [this] { updateAnimation(); }));
    updateAnimation();
    update();
}

void IndustrialWidget::onDetached() { m_timer.stop(); }

void IndustrialWidget::showEvent(QShowEvent *event)
{
    HmiWidget::showEvent(event);
    updateAnimation();
}

void IndustrialWidget::hideEvent(QHideEvent *event)
{
    m_timer.stop();
    HmiWidget::hideEvent(event);
}

QString IndustrialWidget::readingText() const
{
    const QString sample = sampleText();
    return bindingStatus() == BindingStatus::Stale ? tr("旧值 · %1").arg(sample) : sample;
}

QString IndustrialWidget::sampleText() const
{
    if (!m_reading) {
        if (m_dataError) {
            return m_invalidDetail.isEmpty() ? QString::fromUtf8("— · ") + tr("数据异常")
                                             : QString::fromUtf8("— · ") + tr("数据异常（%1）").arg(m_invalidDetail);
        }
        return QString::fromUtf8("— · ") + tr("待数据");
    }
    if (typeName() == QLatin1String("StatusWordPanel"))
        return QStringLiteral("0x%1").arg(
            QString::number(quint32(*m_reading), 16)
                .rightJustified(bitProfile().value(QStringLiteral("width")).toInt() / 4, QLatin1Char('0'))
                .toUpper());
    if (typeName() == QLatin1String("RotaryEncoder")) {
        const qint64 ppr = qint64(encoderPulses()), count = qint64(*m_reading), mag = count < 0 ? -count : count;
        qint64 turns = mag / ppr, millis = ((mag % ppr) * 1000 + ppr / 2) / ppr;
        if (millis == 1000) {
            ++turns;
            millis = 0;
        }
        const QString turnText = QStringLiteral("%1%2.%3")
                                     .arg(count < 0 ? QStringLiteral("-") : QString())
                                     .arg(turns)
                                     .arg(millis, 3, 10, QLatin1Char('0'));
        const auto direction = !m_encoderDirection       ? tr("方向未知")
                               : *m_encoderDirection > 0 ? tr("正向")
                               : *m_encoderDirection < 0 ? tr("反向")
                                                         : tr("停止");
        return tr("计数 %1 · 圈数 %2 · %3").arg(QString::number(*m_reading, 'f', 0), turnText, direction);
    }
    if (typeName() == QLatin1String("DcPowerSupply"))
        return QStringLiteral("%1 V · %2 A · %3")
            .arg(QString::number(m_supply.value(QStringLiteral("voltage")).toDouble(), 'f', 2),
                 QString::number(m_supply.value(QStringLiteral("current")).toDouble(), 'f', 3),
                 m_supply.value(QStringLiteral("mode")).toString());
    if (typeName() == QLatin1String("BmsCellMatrix")) {
        const auto low = std::min_element(m_cells.begin(), m_cells.end()),
                   high = std::max_element(m_cells.begin(), m_cells.end());
        std::ostringstream spread;
        spread.imbue(std::locale::classic());
        spread << std::fixed << std::setprecision(1) << (static_cast<long double>(*high) - *low) * 1000;
        return tr("最低 C%1 %2 V · 最高 C%3 %4 V · Δ %5 mV")
            .arg(std::distance(m_cells.begin(), low) + 1)
            .arg(*low, 0, 'f', 3)
            .arg(std::distance(m_cells.begin(), high) + 1)
            .arg(*high, 0, 'f', 3)
            .arg(QString::fromStdString(spread.str()));
    }
    if (m_sevenSegDigit) {
        return QStringLiteral("%1 (0x%2)")
            .arg(QString::number(*m_sevenSegDigit, 16).toUpper(),
                 QString::number(int(*m_reading), 16).rightJustified(2, QLatin1Char('0')).toUpper());
    }
    if (m_definition.value(QStringLiteral("mode")).toString() == QLatin1String("byte")) {
        return QStringLiteral("0x%1").arg(
            QString::number(int(*m_reading), 16).rightJustified(2, QLatin1Char('0')).toUpper());
    }
    if (m_definition.value(QStringLiteral("mode")).toString() == QLatin1String("flags")) {
        const bool english = language() == kLanguageEnglish;
        const int bits = int(*m_reading);
        if (bits == 0) {
            return m_definition.value(english ? QStringLiteral("clearLabelEn") : QStringLiteral("clearLabel"))
                .toString();
        }
        const auto labels = m_definition.value(english ? QStringLiteral("flagsEn") : QStringLiteral("flags")).toArray();
        QStringList activeLabels;
        const int maxBit = std::min<int>(int(labels.size()), 31);
        for (int bit = 0; bit < maxBit; ++bit) {
            if (bits & (1 << bit))
                activeLabels.append(labels.at(bit).toString());
        }
        return activeLabels.join(english ? QStringLiteral(", ") : QString::fromUtf8("、")); // i18n: ignore
    }
    if (!m_capabilities.states.isEmpty()) {
        const int idx = int(*m_reading);
        if (m_mappedLabel.isEmpty() && (idx < 0 || idx >= m_capabilities.states.size())) {
            return QString::fromUtf8("— · ") + tr("数据异常");
        }
        const QString baseLabel =
            !m_mappedLabel.isEmpty() ? m_mappedLabel : m_capabilities.states.at(idx);
        if (m_capabilities.supportsStateMap && text("valueFormat") == QStringLiteral("编码与状态")) { // i18n: value
            const QString code = m_rawCodeText.isEmpty() ? QString::number(idx) : m_rawCodeText;
            return QStringLiteral("%1 · %2").arg(code, baseLabel);
        }
        return baseLabel;
    }
    QString reading = QLocale::c().toString(*m_reading, 'f', std::clamp(integer("decimals"), 0, 6));
    if (!text("unit").isEmpty()) {
        reading += QLatin1Char(' ') + text("unit");
    }
    if (typeName() == QLatin1String("PowerMeter")) {
        reading += QString::fromUtf8(" · ") + (*m_reading < 0 ? tr("输出") : *m_reading > 0 ? tr("输入") : tr("停止"));
    } else if (m_definition.value(QStringLiteral("motion")).toString() == QLatin1String("signed") ||
               typeName() == QLatin1String("Tachometer")) {
        const bool flow = typeName() == QLatin1String("FlowMeter") || typeName() == QLatin1String("FlowPipe");
        reading += QString::fromUtf8(" · ") + (*m_reading < 0   ? tr("反向")
                                               : *m_reading > 0 ? tr("正向")
                                               : flow           ? tr("零流量")
                                                                : tr("停止"));
    }
    const QString limit = limitText(*m_reading);
    if (!limit.isEmpty()) {
        reading += QString::fromUtf8(" · ") + limit;
    }
    return reading;
}

QString IndustrialWidget::limitText(double value) const
{
    if (!limitsEnabled()) {
        return {};
    }
    if (value <= real("lowLimit")) {
        return tr("低于限值");
    }
    return value >= real("highLimit") ? tr("高于限值") : QString{};
}

QHash<QString, double> IndustrialWidget::svgDrivers() const
{
    const double value = m_reading.value_or(0);
    const bool known = m_reading.has_value();
    const double lo = real("minimum"), hi = real("maximum");
    double level = known && hi > lo
                       ? double(std::clamp((static_cast<long double>(value) - lo) / (static_cast<long double>(hi) - lo),
                                           0.0L, 1.0L))
                       : 0;
    const bool cylinderEnds = typeName() == QLatin1String("Cylinder") && !m_capabilities.numericReadout;
    if (cylinderEnds) {
        level = known && value == 2 ? 1 : 0;
    }
    QHash<QString, double> drivers{{"level", level},
                                   {"meniscus", std::min(1.0, 8 * level)},
                                   {"partial", known && level > 0 && level < 1 ? 1.0 : 0},
                                   {"magnitude", magnitude()},
                                   {"phase", m_phase},
                                   {"known", known ? 1.0 : 0},
                                   {"active", active() ? 1.0 : 0},
                                   {"positive", known && value > 0 ? 1.0 : 0},
                                   {"negative", known && value < 0 ? 1.0 : 0},
                                   {"zero", known && value == 0 ? 1.0 : 0}};
    for (int i = 0; i < 8; ++i) {
        drivers.insert(QStringLiteral("state%1").arg(i), known && value == i ? 1 : 0);
    }
    const int bits = known && value >= 0 && value <= 255 ? int(value) : 0;
    for (int i = 0; i < 8; ++i) {
        drivers.insert(QStringLiteral("bit%1").arg(i), known && (bits & (1 << i)) ? 1 : 0);
    }
    for (int i = 1; i <= 12; ++i) {
        drivers.insert(QStringLiteral("seg%1").arg(i), known && level >= i / 12.0 ? 1 : 0);
    }
    const bool limits = limitsEnabled();
    const auto mark = [&](double threshold) {
        return hi > lo
                   ? double(std::clamp((static_cast<long double>(threshold) - lo) / (static_cast<long double>(hi) - lo),
                                       0.0L, 1.0L))
                   : 0;
    };
    drivers.insert(QStringLiteral("limitsOn"), limits ? 1 : 0);
    drivers.insert(QStringLiteral("lowMark"), limits ? mark(real("lowLimit")) : 0);
    drivers.insert(QStringLiteral("highMark"), limits ? mark(real("highLimit")) : 0);
    drivers.insert(QStringLiteral("lowAlarm"), known && limits && value <= real("lowLimit") ? 1 : 0);
    drivers.insert(QStringLiteral("highAlarm"), known && limits && value >= real("highLimit") ? 1 : 0);
    drivers.insert(QStringLiteral("straight"), text("pipeShape") == QStringLiteral("直管") ? 1 : 0); // i18n: value
    drivers.insert(QStringLiteral("elbow"), text("pipeShape") == QStringLiteral("直管") ? 0 : 1);    // i18n: value
    drivers.insert(QStringLiteral("mirrored"),
                   text("pipeDirection") == QStringLiteral("镜像布局") ? 1 : 0); // i18n: value
    drivers.insert(QStringLiteral("thickness"), std::clamp((real("pipeWidth") - 8) / 18, 0.0, 1.0));
    drivers.insert(QStringLiteral("pistonKnown"), known && (!cylinderEnds || value == 1 || value == 2) ? 1 : 0);
    return drivers;
}

bool IndustrialWidget::limitsEnabled() const
{
    const auto low = bindingFloat(prop("lowLimit").toVariant());
    const auto high = bindingFloat(prop("highLimit").toVariant());
    const bool hasLimits = m_definition.value(QStringLiteral("limits")).toArray().size() == 2 ||
                           typeName() == QLatin1String("BmsCellMatrix");
    return hasLimits && flag("showLimits") && low && high && industrialLimitsValid(*low, *high);
}

QByteArray IndustrialWidget::renderedSvg() const
{
    QString svg = m_definition.value(QStringLiteral("svg")).toString();
    const auto replace = [&svg](const QString &name, const QString &value) {
        svg.replace(QStringLiteral("{{%1}}").arg(name), value);
    };
    const double value = m_reading.value_or(0);
    const bool known = m_reading.has_value();
    const double lo = real("minimum"), hi = real("maximum");
    const bool relayConvention =
        m_capabilities.switchgearColors &&
        text("colorConvention") == QStringLiteral("电力继保(红合/绿分)"); // i18n: value

    if (relayConvention) {
        if (typeName() == QLatin1String("CircuitBreaker") || typeName() == QLatin1String("RelayModule")) {
            svg = replaceColorInGroup(svg, QStringLiteral(R"(<g opacity="{{state0}}">)"),
                                      QStringLiteral(R"(stroke="{{edge}}")"), QStringLiteral(R"(stroke="#3dbd84")"));
        } else if (typeName() == QLatin1String("Contactor")) {
            svg = replaceColorInGroup(svg, QStringLiteral(R"(<g opacity="{{state0}}">)"),
                                      QStringLiteral(R"(stroke="{{edge}}")"), QStringLiteral(R"(stroke="#3dbd84")"));
            svg = replaceColorInGroup(svg, QStringLiteral(R"(<g opacity="{{state1}}">)"),
                                      QStringLiteral(R"(stroke="{{edge}}")"), QStringLiteral(R"(stroke="#e55252")"));
        }
    }

    const auto drivers = svgDrivers();
    const auto templateSlots = m_definition.value(QStringLiteral("slots")).toObject();
    for (auto it = templateSlots.begin(); it != templateSlots.end(); ++it) {
        const auto spec = it.value().toArray();
        const double from = spec.at(1).toDouble(), to = spec.at(2).toDouble();
        replace(it.key(), QString::number(from + (to - from) * drivers.value(spec.at(0).toString()), 'g', 12));
    }
    const bool dark = isDarkTheme();
    QHash<QString, QString> colors{{"ink", dark ? "#e8edf4" : "#273549"},
                                   {"edge", dark ? "#718198" : "#708297"},
                                   {"muted", dark ? "#a4b3c5" : "#64748b"},
                                   {"body", dark ? "#39495e" : "#dbe4ed"},
                                   {"surface", dark ? "#172332" : "#f4f7fa"},
                                   {"accent", accentColor().name()},
                                   {"liquid", "#29a9d6"},
                                   {"warm", "#f49b38"},
                                   {"danger", "#e55252"},
                                   {"green", "#3dbd84"},
                                   {"yellow", "#e8b643"},
                                   {"grain", "#cfa568"}};
    if (relayConvention) {
        if (typeName() == QLatin1String("OnOffValve")) {
            colors[QStringLiteral("accent")] = known && value == 1 ? QStringLiteral("#e55252")
                                             : known && value == 2 ? QStringLiteral("#e8b643")
                                                                   : QStringLiteral("#3dbd84");
        } else {
            colors[QStringLiteral("accent")] = QStringLiteral("#e55252");
            colors[QStringLiteral("danger")] = QStringLiteral("#e8b643");
        }
    }
    if (m_capabilities.hasMediumColor) {
        const QColor custom(text("mediumColor").trimmed());
        if (custom.isValid()) {
            const QString hex = custom.name();
            colors[QStringLiteral("liquid")] = hex;
            colors[QStringLiteral("grain")] = hex;
            if (typeName() == QLatin1String("FlowPipe"))
                colors[QStringLiteral("accent")] = hex;
        }
    }
    if (typeName() == QLatin1String("TractionBattery") && flag("chargeColors") && known) {
        const char *key = value <= real("chargeLow")       ? "chargeLowColor"
                          : value <= real("chargeWarning") ? "chargeWarningColor"
                                                           : "chargeNormalColor";
        const QColor color(text(key));
        if (color.isValid())
            colors[QStringLiteral("green")] = color.name();
    }
    if (!m_mappedColor.isEmpty() && known) {
        const QColor mapped(m_mappedColor);
        if (mapped.isValid()) {
            const QString hex = mapped.name();
            colors[QStringLiteral("green")] = hex;
            colors[QStringLiteral("accent")] = hex;
            colors[QStringLiteral("danger")] = hex;
            colors[QStringLiteral("warm")] = hex;
        }
    }
    for (auto it = colors.begin(); it != colors.end(); ++it) {
        replace(it.key(), it.value());
    }
    const QString reading = !known ? QString::fromUtf8("—")
                            : (m_definition.value(QStringLiteral("mode")).toString() == QLatin1String("byte") ||
                               m_definition.value(QStringLiteral("mode")).toString() == QLatin1String("flags"))
                                ? sampleText()
                                : QLocale::c().toString(value, 'f', std::clamp(integer("decimals"), 0, 6));
    replace(QStringLiteral("reading"), reading.toHtmlEscaped());
    replace(QStringLiteral("degrees"), QString::number(known ? value : 0, 'g', 17));
    const qint64 ppr = qint64(encoderPulses());
    qint64 remainder = known && typeName() == QLatin1String("RotaryEncoder") ? qint64(value) % ppr : 0;
    if (remainder < 0)
        remainder += ppr;
    replace(QStringLiteral("encoderAngle"), QString::number(double(remainder) / ppr * 360, 'g', 17));
    replace(QStringLiteral("forwardOn"),
            m_encoderDirection && *m_encoderDirection > 0 ? QStringLiteral("1") : QStringLiteral("0"));
    replace(QStringLiteral("reverseOn"),
            m_encoderDirection && *m_encoderDirection < 0 ? QStringLiteral("1") : QStringLiteral("0"));
    replace(QStringLiteral("voltageText"),
            known ? QString::number(m_supply.value(QStringLiteral("voltage")).toDouble(), 'f', 2)
                  : QString::fromUtf8("—"));
    replace(QStringLiteral("currentText"),
            known ? QString::number(m_supply.value(QStringLiteral("current")).toDouble(), 'f', 3)
                  : QString::fromUtf8("—"));
    replace(QStringLiteral("cvOn"), known && m_supply.value(QStringLiteral("mode")).toString() == QLatin1String("CV")
                                        ? QStringLiteral("1")
                                        : QStringLiteral("0"));
    replace(QStringLiteral("ccOn"), known && m_supply.value(QStringLiteral("mode")).toString() == QLatin1String("CC")
                                        ? QStringLiteral("1")
                                        : QStringLiteral("0"));
    if (typeName() == QLatin1String("PressureGauge")) {
        const double size = std::min(28.0, 180.0 / reading.size());
        replace(QStringLiteral("readingSize"), QString::number(size, 'g', 12));
    }
    replace(QStringLiteral("unit"), text("unit").toHtmlEscaped());
    replace(QStringLiteral("minLabel"), QString::number(lo, 'g', 6));
    replace(QStringLiteral("maxLabel"), QString::number(hi, 'g', 6));
    QString items;
    const auto itemTemplate = m_definition.value(QStringLiteral("itemSvg")).toString();
    const auto item = [&](const QHash<QString, QString> &local) {
        QString cell = itemTemplate;
        for (auto it = colors.begin(); it != colors.end(); ++it)
            cell.replace(QStringLiteral("{{%1}}").arg(it.key()), it.value());
        for (auto it = local.begin(); it != local.end(); ++it)
            cell.replace(QStringLiteral("{{%1}}").arg(it.key()), it.value());
        return cell;
    };
    const auto n = [](double v) { return QString::number(v, 'g', 14); };
    const auto nameSize = [](const QString &name, double base, double room) {
        double units = 0;
        for (const auto code : name.toUcs4())
            units += code < 128 && code != 'M' && code != 'W' && code != '@' && code != '%' ? .68 : 1;
        return std::min(base, room / std::max(1.0, units));
    };
    if (typeName() == QLatin1String("StatusWordPanel")) {
        const auto profile = bitProfile();
        const int width = profile.value(QStringLiteral("width")).toInt();
        const int columns = width == 16 ? 4 : 2;
        const auto bits = profile.value(QStringLiteral("bits")).toArray();
        for (int i = 0; i < width; ++i) {
            const auto bit = bits.at(i).toObject();
            items += item({{QStringLiteral("x"), n(8 + (i % columns) * 304.0 / columns)},
                           {QStringLiteral("y"), n(8 + (i / columns) * 36)},
                           {QStringLiteral("w"), n(304.0 / columns - 4)},
                           {QStringLiteral("nameSize"),
                            n(nameSize(bit.value(QStringLiteral("name")).toString(), 11, 304.0 / columns - 4 - 28))},
                           {QStringLiteral("name"), bit.value(QStringLiteral("name"))
                                                        .toString()
                                                        .toHtmlEscaped()
                                                        .replace(QLatin1Char('{'), QStringLiteral("&#123;"))
                                                        .replace(QLatin1Char('}'), QStringLiteral("&#125;"))},
                           {QStringLiteral("color"), bit.value(QStringLiteral("color")).toString()},
                           {QStringLiteral("lit"),
                            known && (quint32(value) & (1u << i)) ? QStringLiteral("1") : QStringLiteral("0")}});
        }
    } else if (typeName() == QLatin1String("BmsCellMatrix") && known) {
        const int count = int(m_cells.size()), columns = std::min(count, int(std::ceil(std::sqrt(2.0 * count)))),
                  rows = (count + columns - 1) / columns;
        const double cellW = 304.0 / columns, cellH = 144.0 / rows, gap = std::min(2.0, .1 * std::min(cellW, cellH)),
                     w = cellW - gap, h = cellH - gap;
        const auto low = std::min_element(m_cells.begin(), m_cells.end()),
                   high = std::max_element(m_cells.begin(), m_cells.end());
        const bool limits = limitsEnabled();
        const double lowLim = real("lowLimit"), highLim = real("highLimit");
        for (int i = 0; i < count; ++i) {
            const auto cellValue = m_cells.at(i);
            QString outline;
            if (limits && (cellValue <= lowLim || cellValue >= highLim)) {
                outline = colors.value(QStringLiteral("danger"));
            } else {
                outline = *low == *high        ? colors.value(QStringLiteral("muted"))
                          : cellValue == *low  ? colors.value(QStringLiteral("liquid"))
                          : cellValue == *high ? colors.value(QStringLiteral("warm"))
                                               : colors.value(QStringLiteral("muted"));
            }
            items += item({{QStringLiteral("x"), n(8 + (i % columns) * cellW)},
                           {QStringLiteral("y"), n(8 + (i / columns) * cellH)},
                           {QStringLiteral("w"), n(w)},
                           {QStringLiteral("h"), n(h)},
                           {QStringLiteral("cx"), n(w / 2)},
                           {QStringLiteral("nameY"), n(.39 * h)},
                           {QStringLiteral("valueY"), n(.79 * h)},
                           {QStringLiteral("nameSize"), n(std::min({11.0, .30 * h, .20 * w}))},
                           {QStringLiteral("valueSize"), n(std::min({16.0, .33 * h, .23 * w}))},
                           {QStringLiteral("name"), QStringLiteral("C%1").arg(i + 1)},
                           {QStringLiteral("valueText"), QString::number(cellValue, 'f', 3)},
                           {QStringLiteral("outline"), outline}});
        }
    }
    replace(QStringLiteral("items"), items);
    const QByteArray bytes = svg.toUtf8();
    if (bytes.size() > kMaxRenderedSvgBytes) {
        return {};
    }
    return bytes;
}

void IndustrialWidget::paintEvent(QPaintEvent *)
{
    // Scrolling back into a viewport repaints a child without showing it again.
    updateAnimation();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(isDarkTheme() ? QColor("#e8edf4") : QColor("#273549"));
    const bool titleVisible = flag("showTitle");
    const bool valueVisible = flag("showValue");
    const bool stale = bindingStatus() == BindingStatus::Stale;
    const bool centered = text("textLayout") == QStringLiteral("中心偏移"); // i18n: value
    const qreal lineHeight = std::max(22, painter.fontMetrics().height());
    const qreal gap = 2;
    const qreal top = !centered && titleVisible ? lineHeight + gap : 0;
    const qreal bottom = stale || (!centered && valueVisible) ? lineHeight + gap : 0;
    const QRectF available(4, 4 + top, width() - 8, std::max<qreal>(1, height() - 8 - top - bottom));
    QRectF graphic = available;
    const QByteArray svgBytes = renderedSvg();
    QSvgRenderer renderer;
    if (!svgBytes.isEmpty() && svgBytes.size() <= kMaxRenderedSvgBytes) {
        renderer.load(svgBytes);
    }
    if (renderer.isValid()) {
        int rotation = 0;
        bool mirror = false;
        if (m_capabilities.rotatable) {
            const QString rotText = text("graphicRotation");
            if (rotText == QStringLiteral("90°"))
                rotation = 90;
            else if (rotText == QStringLiteral("180°"))
                rotation = 180;
            else if (rotText == QStringLiteral("270°"))
                rotation = 270;
            mirror = flag("graphicMirror");
        }
        const QSizeF viewSize = renderer.viewBoxF().size();
        const bool quarterTurn = rotation == 90 || rotation == 270;
        QSizeF visualSize = quarterTurn ? QSizeF(viewSize.height(), viewSize.width()) : viewSize;
        visualSize.scale(available.size(), Qt::KeepAspectRatio);
        graphic = QRectF(available.center() - QPointF(visualSize.width() / 2, visualSize.height() / 2), visualSize);
        painter.save();
        if (stale) {
            painter.setOpacity(0.6);
        } else if (blinking()) {
            const qreal pulse = 0.675 + 0.325 * std::cos(2.0 * M_PI * m_blinkPhase);
            painter.setOpacity(pulse);
        }
        if (rotation != 0 || mirror) {
            const QSizeF drawSize = quarterTurn ? QSizeF(visualSize.height(), visualSize.width()) : visualSize;
            painter.translate(graphic.center());
            if (rotation != 0)
                painter.rotate(rotation);
            if (mirror)
                painter.scale(-1.0, 1.0);
            renderer.render(&painter,
                            QRectF(-drawSize.width() / 2.0, -drawSize.height() / 2.0, drawSize.width(), drawSize.height()));
        } else {
            renderer.render(&painter, graphic);
        }
        painter.restore();
    }
    if (titleVisible) {
        const QRectF titleRect =
            centered ? QRectF(4 + integer("titleOffsetX"), height() / 2.0 + integer("titleOffsetY") - lineHeight / 2,
                              width() - 8, lineHeight)
                     : QRectF(4, graphic.top() - gap - lineHeight, width() - 8, lineHeight);
        const QString fallbackTitle =
            (language() == kLanguageEnglish && !m_definition.value(QStringLiteral("en")).toString().trimmed().isEmpty())
                ? m_definition.value(QStringLiteral("en")).toString().trimmed()
                : m_definition.value(QStringLiteral("name")).toString();
        const QString title = text("title").isEmpty() ? fallbackTitle : text("title");
        painter.drawText(titleRect, Qt::AlignCenter,
                         painter.fontMetrics().elidedText(title, Qt::ElideRight, int(titleRect.width())));
    }
    if (stale) {
        const QRectF statusRect(4, graphic.bottom() + gap, width() - 8, lineHeight);
        const QString status = valueVisible ? readingText() : tr("数据已过期");
        painter.drawText(statusRect, Qt::AlignCenter,
                         painter.fontMetrics().elidedText(status, Qt::ElideRight, int(statusRect.width())));
    } else if (valueVisible) {
        const QRectF valueRect =
            centered ? QRectF(4 + integer("valueOffsetX"), height() / 2.0 + integer("valueOffsetY") - lineHeight / 2,
                              width() - 8, lineHeight)
                     : QRectF(4, graphic.bottom() + gap, width() - 8, lineHeight);
        const QString footer =
            typeName() == QLatin1String("PressureGauge") && m_reading ? limitText(*m_reading) : readingText();
        painter.drawText(valueRect, Qt::AlignCenter,
                         painter.fontMetrics().elidedText(footer, Qt::ElideRight, int(valueRect.width())));
    }
}
} // namespace fhmi
