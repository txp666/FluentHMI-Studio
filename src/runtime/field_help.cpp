#include "runtime/field_help.h"

#include "core/i18n.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QFontDatabase>
#include <QtGui/QGuiApplication>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTreeWidgetItemIterator>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
namespace {

QString tr(const char *text) { return QCoreApplication::translate("FieldHelp", text); }

QUrl documentationUrl(const QString &path)
{
    const QUrl root(QStringLiteral("https://github.com/txp666/FluentHMI-Studio/blob/main/docs/"));
    return root.resolved(QUrl(path));
}

QString packagedExample(const QUrl &url)
{
    const auto root = documentationUrl(QStringLiteral("../examples/"));
    if (url.host() != root.host() || !url.path().startsWith(root.path()) || !url.path().endsWith(u".uidp"))
        return {};
    const auto relative = QStringLiteral("examples/") + url.path().mid(root.path().size());
    const QDir program(QCoreApplication::applicationDirPath());
    for (const auto &directory : {program.absolutePath(), program.absoluteFilePath(QStringLiteral("../Resources"))}) {
        const QFileInfo sample(QDir(directory).filePath(relative));
        if (sample.isFile())
            return sample.absoluteFilePath();
    }
    return {};
}

struct GuideSection
{
    QString title;
    int level = 0;
    QUrl url;
    QString markdown;
};

QString guidePath(bool english, bool conversion = false)
{
    if (conversion)
        return english ? QStringLiteral("help/conversion-expressions.en.md")
                       : QStringLiteral("help/conversion-expressions.zh.md");
    return english ? QStringLiteral("guide.en.md") : QStringLiteral("guide.zh.md");
}

QList<GuideSection> guideSections(const QString &path)
{
    QFile file(QStringLiteral(":/fluenthmi/help/") + QFileInfo(path).fileName());
    if (!file.open(QIODevice::ReadOnly))
        return {};

    static const QRegularExpression heading(QStringLiteral(R"(^ {0,3}(#{1,3})[ \t]+(.+)$)"));
    static const QRegularExpression fenceLine(QStringLiteral(R"(^ {0,3}(\x60{3,}|~{3,})(.*)$)"));
    static const QRegularExpression punctuation(QStringLiteral("[^\\p{L}\\p{N} _-]"));
    const auto base = documentationUrl(path);
    QList<GuideSection> sections;
    GuideSection section;
    QString fence;
    for (const auto &line : QString::fromUtf8(file.readAll()).split(u'\n')) {
        if (const auto opening = fenceLine.match(line); opening.hasMatch()) {
            const auto marker = opening.captured(1);
            if (fence.isEmpty())
                fence = marker;
            else if (marker.startsWith(fence) && opening.captured(2).trimmed().isEmpty())
                fence.clear();
        } else if (const auto match = heading.match(line); fence.isEmpty() && match.hasMatch()) {
            if (section.level)
                sections.append(std::move(section));
            section = {match.captured(2).trimmed(), int(match.capturedLength(1)), base, {}};
            if (section.level > 1)
                section.url.setFragment(section.title.toLower().remove(punctuation).replace(u' ', u'-'));
        }
        section.markdown += line + u'\n';
    }
    if (section.level)
        sections.append(std::move(section));
    return sections;
}

constexpr int GuideUrlRole = Qt::UserRole;
constexpr int GuideMarkdownRole = Qt::UserRole + 1;

QTreeWidgetItem *addGuideSection(QTreeWidgetItem *parent, const GuideSection &section)
{
    auto *item = new QTreeWidgetItem(parent, {section.title});
    item->setToolTip(0, section.title);
    item->setData(0, GuideUrlRole, section.url);
    item->setData(0, GuideMarkdownRole, section.markdown);
    return item;
}

QTreeWidgetItem *populateGuideTree(QTreeWidget *tree, bool english)
{
    struct Group
    {
        const char *title;
        const char *firstChinese;
        const char *firstEnglish;
    };
    static const Group groups[] = {
        {QT_TR_NOOP("快速入门"), "", ""},
        {QT_TR_NOOP("连接与通信"),
         "配置连接与收发方向", "connections-and-routing"}, // i18n: ignore
        {QT_TR_NOOP("取值与转换"),
         "把设备读数显示出来", "bind-a-device-reading"}, // i18n: ignore
        {QT_TR_NOOP("发送与帧模板"),
         "发送确认与周期任务", "commands-confirmation-and-periodic-tasks"}, // i18n: ignore
        {QT_TR_NOOP("工程数据与自动化"),
         "工程数据与报警", "project-data-and-alarms"}, // i18n: ignore
        {QT_TR_NOOP("界面设计"),
         "分页导航与控件外观", "pages-and-widget-appearance"}, // i18n: ignore
        {QT_TR_NOOP("排错与交付"),
         "核对报文与排错", "inspect-traffic-and-troubleshoot"}, // i18n: ignore
    };
    constexpr int conversionGroup = 2;
    tree->clear();
    QList<QTreeWidgetItem *> roots;
    for (const auto &group : groups) {
        auto *item = new QTreeWidgetItem(tree, {tr(group.title)});
        item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
        roots.append(item);
    }

    auto *group = roots.first();
    auto *chapter = group;
    for (const auto &section : guideSections(guidePath(english))) {
        if (section.level <= 2) {
            for (qsizetype index = 1; index < roots.size(); ++index) {
                const auto *start = english ? groups[index].firstEnglish : groups[index].firstChinese;
                if (section.url.fragment() == QString::fromUtf8(start)) {
                    group = roots.at(index);
                    break;
                }
            }
            chapter = addGuideSection(group, section);
        } else {
            addGuideSection(chapter, section);
        }
    }
    group = roots.at(conversionGroup);
    chapter = group;
    for (const auto &section : guideSections(guidePath(english, true))) {
        if (section.level == 1)
            chapter = addGuideSection(group, section);
        else
            addGuideSection(chapter, section);
    }
    if (!english) {
        const auto addReferenceDoc = [&](int groupIndex, const QString &docPath) {
            auto *targetRoot = roots.at(groupIndex);
            QTreeWidgetItem *docChapter = targetRoot;
            QTreeWidgetItem *subChapter = docChapter;
            for (const auto &sec : guideSections(docPath)) {
                if (sec.level == 1) {
                    docChapter = addGuideSection(targetRoot, sec);
                    subChapter = docChapter;
                } else if (sec.level == 2) {
                    subChapter = addGuideSection(docChapter, sec);
                } else {
                    addGuideSection(subChapter, sec);
                }
            }
        };
        addReferenceDoc(1, QStringLiteral("uidp/modbus-map.md"));
        addReferenceDoc(1, QStringLiteral("uidp/protocols-and-plugins.md"));
        addReferenceDoc(4, QStringLiteral("uidp/test-sequencer-and-ads.md"));
        addReferenceDoc(5, QStringLiteral("uidp/industrial.md"));
        addReferenceDoc(5, QStringLiteral("uidp/electronics.md"));
        addReferenceDoc(5, QStringLiteral("uidp/vision-and-packs.md"));
        addReferenceDoc(6, QStringLiteral("uidp/runtime-policy.md"));
        addReferenceDoc(6, QStringLiteral("uidp/sealed-delivery.md"));
    }
    roots.first()->setExpanded(true);
    group->setExpanded(true);
    return roots.first()->child(0);
}

QTreeWidgetItem *guideItem(QTreeWidget *tree, const QUrl &url)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->data(0, GuideUrlRole).toUrl() == url)
            return *it;
    }
    return nullptr;
}

void selectGuideItem(QTreeWidget *tree, QTreeWidgetItem *item)
{
    if (!item)
        return;
    for (auto *parent = item->parent(); parent; parent = parent->parent())
        parent->setExpanded(true);
    tree->setCurrentItem(item);
    tree->scrollToItem(item);
}

struct HelpText
{
    const char *title;
    const char *body;
};

struct HelpContent
{
    FieldHelpTopic topic;
    const char *key;
    const char *title;
    const char *introduction;
    QList<HelpText> examples;
    QList<HelpText> details;
    const char *reference;
    const char *englishReference = nullptr;
};

// Keep labels and explanations on one line for tools/check_i18n.py.
// Examples contain only the text to paste into the named field.
// clang-format off
const HelpContent topics[] = {
    {FieldHelpTopic::PageNavigation, "layout.pages", QT_TR_NOOP("分页与导航"),
        QT_TR_NOOP("先添加页面，再用「当前编辑页」选择画布正在编辑的一页。「运行时启动页」决定运行时先打开哪页。"),
        {},
        {
            {QT_TR_NOOP("调整页面"), QT_TR_NOOP("改名或调整顺序会保留该页内容。删除页面时，其中的控件移到相邻页。")},
            {QT_TR_NOOP("导航风格"), QT_TR_NOOP("经典选项卡、下划线、分段和文档页签都使用同一组页面。")},
        },
        "guide.zh.md#分页导航与控件外观", "guide.en.md#pages-and-widget-appearance"}, // i18n: ignore
    {FieldHelpTopic::WidgetAppearance, "widget.appearance", QT_TR_NOOP("控件风格"),
        QT_TR_NOOP("在属性中选择风格。强调按钮适合主要操作，透明卡片适合需要露出背景的位置。"),
        {},
        {
            {QT_TR_NOOP("预览效果"), QT_TR_NOOP("在预览里检查文字与背景对比度。控件风格沿用当前主题，收发设置单独配置。")},
        },
        "guide.zh.md#分页导航与控件外观", "guide.en.md#pages-and-widget-appearance"}, // i18n: ignore
    {FieldHelpTopic::SelectionStyles, "widget.selection", QT_TR_NOOP("选择控件与开关"),
        QT_TR_NOOP("下拉、分段和单选组共用选项。开关和复选框共用开关判定与发送配置。"),
        {},
        {
            {QT_TR_NOOP("选项值"), QT_TR_NOOP("本地选项留空发送值时使用文字。选工程枚举表时使用枚举数值，收到未知码会清空选择。")},
            {QT_TR_NOOP("开关回读"), QT_TR_NOOP("设备用 1 表示开、2 表示关时，判定方式选「等于指定值」，分别填 1 和 2。设备回读只更新显示。")},
        },
        "uidp/alarms.md#枚举显示", "guide.en.md#pages-and-widget-appearance"}, // i18n: ignore
    {FieldHelpTopic::NumberInput, "input.number", QT_TR_NOOP("整数与小数输入"),
        QT_TR_NOOP("要输入 23.5，把「数值模式」设为小数、小数位数设为 1，并按需要填步长 0.5。"),
        {},
        {
            {QT_TR_NOOP("设备数据类型"), QT_TR_NOOP("单位后缀只用于显示。发小数前按设备协议选择数据类型，例如 float32。")},
            {QT_TR_NOOP("提交输入"), QT_TR_NOOP("键入后按回车或离开输入框。步进按钮每步提交；启用变化下发后，提交会发送。")},
        },
        "uidp/commands.md", "guide.en.md#commands-confirmation-and-periodic-tasks"},
    {FieldHelpTopic::LineInputLimits, "input.limits", QT_TR_NOOP("数值输入与范围"),
        QT_TR_NOOP("在输入框的「输入类型」中选择整数或小数。要输入 12.3，选小数。文本类型允许自由输入。输入下限和上限各自可以留空，填写的边界值也允许输入。"),
        {{QT_TR_NOOP("输入上限示例"), "255"}},
        {
            {QT_TR_NOOP("限制卡号范围"), QT_TR_NOOP("将下限设为 1、上限设为 255。默认「拒绝输入」，填 300 时提示并阻止发送。选择「调整至边界值」时，提交 300 会显示并使用 255。可在「输入提示」填写允许范围。")},
            {QT_TR_NOOP("何时使用数值"), QT_TR_NOOP("开启「仅输入」后，由引用该输入框的按钮或周期任务取值。允许输入框直接发送时，用回车下发。离开输入框会校验并应用已设置的边界修正。绑定工程参数时，回车或离开输入框会提交参数。")},
        },
        "guide.zh.md#数值输入与范围", "guide.en.md#numeric-input-and-limits"}, // i18n: ignore
    {FieldHelpTopic::AlarmFilters, "alarm.filters", QT_TR_NOOP("报警筛选"),
        QT_TR_NOOP("用关键词、级别、状态和时间缩小列表范围。清除筛选可重新查看全部。"),
        {},
        {
            {QT_TR_NOOP("时间筛选"), QT_TR_NOOP("当前报警按触发时间筛选，历史按每条事件时间筛选。自定义时间包含起止时刻。")},
            {QT_TR_NOOP("确认和导出"), QT_TR_NOOP("在当前报警中确认或消音。历史页可导出筛选结果或全部历史。")},
        },
        "uidp/alarms.md#列表筛选"}, // i18n: ignore
    {FieldHelpTopic::CanRecovery, "can.recovery", QT_TR_NOOP("总线关闭自动恢复"),
        QT_TR_NOOP("控制器进入 Bus-off 后，可尝试恢复该通道。先核对设备速率、接线和终端电阻。"),
        {},
        {
            {QT_TR_NOOP("按适配器设置"), QT_TR_NOOP("PCAN 使用驱动恢复，支持的 ZLG 通道由 Studio 自动尝试。SocketCAN 按卡片提示配置 restart-ms。")},
            {QT_TR_NOOP("设备掉线"), QT_TR_NOOP("USB 拔出或设备失联时，恢复设备后重新连接。")},
        },
        "uidp/can.md#设备识别自动恢复与负载"}, // i18n: ignore
    {FieldHelpTopic::EnumDisplay, "display.enum", QT_TR_NOOP("枚举显示"),
        QT_TR_NOOP("打开「编辑枚举」，给设备状态码填写文字和颜色。保存为工程枚举表后，可以在多个控件引用。"),
        {},
        {
            {QT_TR_NOOP("多状态小灯"), QT_TR_NOOP("将小灯设为「多状态」，每行设置熄灭、常亮或闪烁。用预览值检查对应的灯效。")},
            {QT_TR_NOOP("状态徽标"), QT_TR_NOOP("数值显示选择「状态徽标」和枚举格式，例如把 1 显示为绿色的「运行」。")},
        },
        "uidp/alarms.md#枚举显示", "guide.en.md#pages-and-widget-appearance"}, // i18n: ignore
    {FieldHelpTopic::RangeColors, "display.ranges", QT_TR_NOOP("区间颜色"),
        QT_TR_NOOP("为每个区间填写下限和颜色，下限包含本值。按下限从小到大排列。"),
        {},
        {
            {QT_TR_NOOP("低值颜色"), QT_TR_NOOP("让首行下限留空，可给所有低于下一行下限的数值设置颜色。")},
            {QT_TR_NOOP("检查边界"), QT_TR_NOOP("例如第二行下限为 80，数值刚好等于 80 时就用第二行的颜色。")},
        },
        "uidp/alarms.md#区间颜色", "guide.en.md#pages-and-widget-appearance"}, // i18n: ignore
    {FieldHelpTopic::ValueThreshold, "display.threshold", QT_TR_NOOP("电量分段变色"),
        QT_TR_NOOP("先开启「电量分段变色」，再填写低电量上限和预警上限。"),
        {},
        {
            {QT_TR_NOOP("边界示例"), QT_TR_NOOP("低电量填 20、预警填 40。20% 用低电量色，40% 用预警色，超过 40% 用正常色。")},
        },
        "uidp/industrial.md#文字锁定与电池颜色"}, // i18n: ignore
    {FieldHelpTopic::AutomationRules, "project.rules", QT_TR_NOOP("联动规则"),
        QT_TR_NOOP("选择触发时机和目标，按表格顺序执行动作。条件与动作表达式都读取工程数据点的当前有效值。"),
        {{QT_TR_NOOP("心跳参数每次加一，到 100 时回到 0"), "(T[\"hb\"] + 1) % 100"}},
        {{QT_TR_NOOP("条件变化"), QT_TR_NOOP("首次为真或从假变真时触发「条件成立」。已知为真再变假时触发「条件恢复」。数据暂时无效时保留上次状态。")},
         {QT_TR_NOOP("页签范围"), QT_TR_NOOP("只有所选页及其所有上级页签都在显示时，页内的定时循环才运行。工程停止时先执行离开页签，再执行工程停止规则。")}},
        "uidp/alarms.md#联动规则", "guide.en.md#automation-rules"}, // i18n: ignore
    {FieldHelpTopic::ProjectLogic, "project.logic", QT_TR_NOOP("工程数据"),
        QT_TR_NOOP("在左侧打开「工程数据」，按分类或通信拓扑浏览数据点。选中一行编辑来源或试算公式，多选可批量修改。"),
        {
            {QT_TR_NOOP("温度报警条件，数据点名称为 temperature"), "T[\"temperature\"] > 80"},
        },
        {
            {QT_TR_NOOP("待处理异常"), QT_TR_NOOP("点击异常定位到字段或画布控件。缺少数据点时可按原名补建。")},
            {QT_TR_NOOP("独立窗口打开"), QT_TR_NOOP("把工作台移到第二块屏幕，两个窗口共用保存、撤销和重做。关闭浮窗即可收回。")},
            {QT_TR_NOOP("共用读数"), QT_TR_NOOP("建好数据点后，多个显示和曲线可绑定同一个点。检查「工程数据监视」中的来源和质量。")},
            {QT_TR_NOOP("报警生命周期"), QT_TR_NOOP("条件为真时触发，为假时恢复。确认用于处理报警，消音用于停止本次声音。")},
            {QT_TR_NOOP("自动测试与录波"), QT_TR_NOOP("在「测试序列」编排扫码、设值回读、上下限与视觉判定工步并导出离线质检报告；在预览或运行器开启 SQLite 数据记录与 4D 故障录波。")},
        },
        "guide.zh.md#工程数据与报警", "guide.en.md#project-data-and-alarms"}, // i18n: ignore
    {FieldHelpTopic::IndustrialTextLayout, "industrial.text-layout", QT_TR_NOOP("工业组件文字定位"),
        QT_TR_NOOP("分别选择是否显示标题和读值。需要把读值放在图形中间时，选择「中心偏移」。"),
        {},
        {
            {QT_TR_NOOP("调整偏移"), QT_TR_NOOP("两个方向都填 0 时位于中心。水平正值向右，垂直正值向下，单位为画布像素。")},
            {QT_TR_NOOP("悬浮读值"), QT_TR_NOOP("需要给图形留空间时，隐藏常驻读值并开启悬浮提示。")},
        },
        "uidp/industrial.md#标题读值和悬浮提示"}, // i18n: ignore
    {FieldHelpTopic::DataBinding, "data.binding", QT_TR_NOOP("接收数据与控件取值"),
        QT_TR_NOOP("先在「接收与绑定」选来源连接，再按数据格式选解析模式和字段。"),
        {
            {QT_TR_NOOP("收到 temperature=25.3 时的键值字段"), "temperature"},
            {QT_TR_NOOP("从 JSON 数组的第一项取温度"), "data.sensors.0.temp"},
        },
        {
            {QT_TR_NOOP("选择取值方式"), QT_TR_NOOP("键值文本或已解析字段用「键值匹配」，嵌套 JSON 用「JSON路径」；Modbus、S7、OPC UA、三菱 MC、SCPI、倍福 ADS、CAN 与协议插件可在「工程数据」集中建点并多处复用。")},
            {QT_TR_NOOP("读数没刷新"), QT_TR_NOOP("在接收卡检查完整报文，再核对来源、子通道、字段或地址。")},
        },
        "uidp/data.md", "guide.en.md#bind-a-device-reading"},
    {FieldHelpTopic::TransformExpression, "data.expression", QT_TR_NOOP("转换表达式"),
        QT_TR_NOOP("value 是本次取到的原值。表达式用于显示和记录前的单位换算、取位或判断。"),
        {
            {QT_TR_NOOP("把原值 253 显示为 25.3"), "value * 0.1"},
            {QT_TR_NOOP("将换算结果舍入到两位小数"), "round(value / 10, 2)"},
            {QT_TR_NOOP("取整数状态字的第 4 位，位号从 0 开始"), "(value >> 4) & 1"},
        },
        {
            {QT_TR_NOOP("小数位数"), QT_TR_NOOP("要将 12.3 显示为 12.30，在工程数据点或数值显示中设置两位小数。")},
            {QT_TR_NOOP("多个信号"), QT_TR_NOOP("在「数据与报警」建计算数据点，用 T 引用其他点。发送值的编码在发送配置中填写。")},
            {QT_TR_NOOP("计算失败"), QT_TR_NOOP("在工程数据监视中查看设备点的换算质量。用可视化取值测试除以零等边界样例。")},
        },
        "https://hmi.modusignal.cn/tutorials/conversion-expressions/?lang=zh",
        "https://hmi.modusignal.cn/tutorials/conversion-expressions/?lang=en"},
    {FieldHelpTopic::CommandTemplates, "command.templates", QT_TR_NOOP("发送模式与模板"),
        QT_TR_NOOP("在「操作与发送」选择目标和编码方式。模板中的 {value} 会被本次输入或命令内容替换。"),
        {
            {QT_TR_NOOP("文本示例，输入 75 发送 SPEED=75"), "SPEED={value}"},
            {QT_TR_NOOP("JSON 示例，保留数值类型"), "{\"cmd\":\"setSpeed\",\"value\":{value}}"},
        },
        {
            {QT_TR_NOOP("方式按设备选"), QT_TR_NOOP("文本按需要选择换行符。HEX 可直接填十六进制字节，也可用数值类型打包。")},
            {QT_TR_NOOP("下发前核对"), QT_TR_NOOP("先用「发送预览」检查结果，再连设备测试。按钮需要取多个输入时，打开「编辑发送配置」。")},
        },
        "uidp/commands.md", "guide.en.md#commands-confirmation-and-periodic-tasks"},
    {FieldHelpTopic::CommandInputs, "command.inputs", QT_TR_NOOP("按钮的发送来源"),
        QT_TR_NOOP("打开按钮的「编辑发送配置」，可选已有输入框和下拉框。点击按钮时读取各项的当前值。"),
        {
            {QT_TR_NOOP("两项文本输入的发送模板"), "SPEED={p1},MODE={p2}"},
        },
        {
            {QT_TR_NOOP("下拉值"), QT_TR_NOOP("本地选项用发送值，留空则用选项文字。引用工程枚举表时用枚举码。")},
            {QT_TR_NOOP("只让按钮发送"), QT_TR_NOOP("输入框开启「仅输入」，使用来源的下拉框关闭选中下发。用发送预览核对输入顺序和内容。")},
        },
        "uidp/commands.md#一个按钮合并多个输入", "guide.en.md#commands-confirmation-and-periodic-tasks"}, // i18n: ignore
    {FieldHelpTopic::HexSendConversion, "command.hex-conversion", QT_TR_NOOP("HEX 发送换算"),
        QT_TR_NOOP("「发送数值换算」先计算 value，再按所选数据类型和字节序编码。下面的表达式把 12.3 换算成 123。"),
        {{QT_TR_NOOP("发送数值换算示例"), "round(value * 10)"}},
        {
            {QT_TR_NOOP("输入框回车下发"), QT_TR_NOOP("将输入类型设为小数，关闭「仅输入」，将发送模式设为 HEX，数据类型选 uint16，发送模板填 {value}，再粘贴换算式。输入 12.3 后按回车，大端发送 00 7B，小端发送 7B 00。")},
            {QT_TR_NOOP("按钮读取输入框"), QT_TR_NOOP("按钮选择 HEX，打开「编辑发送配置」。在输入列表选取该输入框，数据类型选 uint16，在该行填写换算式，模板使用对应变量，例如 {p1}。也可给帧模板的数值字段设置换算。")},
            {QT_TR_NOOP("检查发送结果"), QT_TR_NOOP("发送预览可核对换算值与实际字节。若用 uint8 发送 25.6，结果 256 超出范围，整次发送会被拒绝。")},
        },
        "guide.zh.md#hex-发送换算", "guide.en.md#hex-send-conversions"}, // i18n: ignore
    {FieldHelpTopic::ModbusAddressing, "modbus.addressing", QT_TR_NOOP("Modbus 地址与采集"),
        QT_TR_NOOP("先选寄存器区，再填从 0 开始的协议地址。手册用 40001 表示第一个保持寄存器时，地址应填 0。"),
        {
            {QT_TR_NOOP("模拟从站的初始值"), "hr10=1234\nco3=1"},
        },
        {
            {QT_TR_NOOP("自动轮询"), QT_TR_NOOP("链路选择相应的 Modbus 模式，绑定提供从站、区和地址。采集周期填 0，沿用连接卡的默认周期。")},
            {QT_TR_NOOP("写入宽度"), QT_TR_NOOP("16、32 和 64 位值分别占 1、2 和 4 个寄存器。写入 32 位或 64 位值时使用 FC16，并核对寄存器序。")},
        },
        "uidp/connections.md#modbus-主站与从站", "tutorials/17-frame-io.en.md#176-mixed-modbus-registers"}, // i18n: ignore
    {FieldHelpTopic::ModbusPollingParameters, "modbus.poll-parameters", QT_TR_NOOP("按参数控制 Modbus 轮询"),
        QT_TR_NOOP("在工程数据中新增布尔参数 ReadEnabled，初值为 false，再新增数值参数 PollInterval，初值为 100。"),
        {},
        {
            {QT_TR_NOOP("选择轮询参数"), QT_TR_NOOP("在 Modbus 绑定中，把「自动读取开关参数」设为 ReadEnabled，把「采集周期参数」设为 PollInterval。让开关绑定 ReadEnabled，让整数输入框绑定 PollInterval。")},
            {QT_TR_NOOP("在运行时调节"), QT_TR_NOOP("连接设备后，开启开关开始按 100 ms 轮询。输入 500 并按回车，周期改为 500 ms。关闭开关会暂停自动读取，手动 FC03 读取按钮仍可用。")},
            {QT_TR_NOOP("周期设为 0 或无效"), QT_TR_NOOP("周期参数接受 0–60000 ms 的整数。填 0 沿用绑定的采集周期，绑定周期也为 0 时使用连接卡默认周期。参数无效时对应绑定暂停自动读取。")},
        },
        "guide.zh.md#按参数控制-modbus-轮询", "guide.en.md#control-modbus-polling-with-parameters"}, // i18n: ignore
    {FieldHelpTopic::S7Addressing, "s7.addressing", QT_TR_NOOP("S7 地址与连接"),
        QT_TR_NOOP("绑定或发送时先选 S7 卡，再填写绝对地址和与地址宽度相符的数据类型。"),
        {
            {QT_TR_NOOP("DB1 字节 4 的 REAL 值"), "DB1.DBD4"},
            {QT_TR_NOOP("DB1 字节 0 的第 1 位，类型 BOOL"), "DB1.DBX0.1"},
        },
        {
            {QT_TR_NOOP("连接参数"), QT_TR_NOOP("按设备填写 IPv4、端口、机架、插槽和连接类型。默认端口为 102。")},
            {QT_TR_NOOP("读写范围"), QT_TR_NOOP("使用 Classic S7 绝对地址访问。输入区 I 只读，DB 需要允许绝对地址访问。")},
        },
        "tutorials/13-s7-plc.zh.md", "tutorials/13-s7-plc.en.md"},
    {FieldHelpTopic::ReceiveFraming, "receive.framing", QT_TR_NOOP("接收分帧与字段"),
        QT_TR_NOOP("先确定一帧在哪里结束，再定义从哪里取字段。「跟随工程」使用工程的帧格式。"),
        {
            {QT_TR_NOOP("文本的行结束符"), "\\n"},
            {QT_TR_NOOP("HEX 字段表的一行，温度为大端 uint16"), "temperature,0,2,uint16"},
        },
        {
            {QT_TR_NOOP("找帧的结尾"), QT_TR_NOOP("文本默认按换行分帧。HEX 至少设置一种结束条件，例如固定长度、帧尾、长度字段或空闲超时。")},
            {QT_TR_NOOP("核对偏移"), QT_TR_NOOP("字段偏移从帧头以后算，长度和校验的位置从整帧开头算。粘贴样例报文后用「解析预览」核对。")},
        },
        "uidp/connections.md#工程帧格式模板", "guide.en.md#shared-frame-templates"}, // i18n: ignore
    {FieldHelpTopic::CanInitialState, "can.initial-state", QT_TR_NOOP("发送初值映射"),
        QT_TR_NOOP("将设备反馈中的值作为第一次发送的初值，再改本次要写的信号。映射左侧是发送报文，右侧是反馈报文。"),
        {
            {QT_TR_NOOP("复制 HMI 与 IO 中的同名信号"), "HMI=IO"},
        },
        {
            {QT_TR_NOOP("首次发送前"), QT_TR_NOOP("先收到有效且未过期的反馈。接收过滤需放行对应报文，重连后重新等待反馈。")},
            {QT_TR_NOOP("后续发送"), QT_TR_NOOP("后续按信号下发沿用本连接已经发送的值。不同名的信号可逐项填写字段映射。")},
        },
        "uidp/can.md#发送与监视"}, // i18n: ignore
    {FieldHelpTopic::CanSignalCommand, "can.signal-command", QT_TR_NOOP("CAN 信号发送模板"),
        QT_TR_NOOP("先选择 CAN 报文，再用「信号名={value}」设置目标信号。"),
        {
            {QT_TR_NOOP("设置 B4b4 信号的值"), "B4b4={value}"},
        },
        {
            {QT_TR_NOOP("使用实际信号名"), QT_TR_NOOP("以 DBC 或可视化编辑器中的信号名为准。发送前用预览核对 ID、值和载荷。")},
            {QT_TR_NOOP("保留其他信号"), QT_TR_NOOP("按信号发送时保留当前发送状态。需要从设备状态初始化时，在连接卡设置「发送初值映射」。")},
        },
        "uidp/can.md#发送与监视"}, // i18n: ignore
    {FieldHelpTopic::PeriodicSend, "command.periodic", QT_TR_NOOP("周期发送"),
        QT_TR_NOOP("给按钮或数据发送卡填写发送间隔，单位毫秒。运行时点原控件或打开「周期任务」停止。"),
        {
            {QT_TR_NOOP("每秒发送一次"), "1000"},
        },
        {
            {QT_TR_NOOP("运行中改值"), QT_TR_NOOP("每轮读取当前输入并重新组帧。输入无效时跳过该轮，可在任务列表查看原因。")},
            {QT_TR_NOOP("断开后"), QT_TR_NOOP("目标断开或运行结束时停止任务。重新连接后可手动启动。")},
        },
        "uidp/commands.md#周期发送", "guide.en.md#commands-confirmation-and-periodic-tasks"}, // i18n: ignore
    {FieldHelpTopic::ReplyWait, "command.reply", QT_TR_NOOP("等待设备回复"),
        QT_TR_NOOP("在文本、JSON、HEX 或 CAN 单次发送中开启。选择目标连接，运行时根据设备回复显示结果。"),
        {
            {QT_TR_NOOP("成功条件"), "OK"},
            {QT_TR_NOOP("失败条件"), "ERR"},
        },
        {
            {QT_TR_NOOP("匹配规则"), QT_TR_NOOP("文本和 JSON 匹配子串，HEX 匹配字节序列，CAN 匹配应用载荷的 HEX 前缀。先检查失败条件。两个条件均留空时，收到任意回复即成功。")},
            {QT_TR_NOOP("回复报文 ID"), QT_TR_NOOP("CAN 回复 ID 留空时优先使用 ISO-TP 配对。UDS 0x78 会将等待时间重置为至少 5 秒。")},
            {QT_TR_NOOP("回复超时(ms)"), QT_TR_NOOP("从实际发送后开始计时。超时未匹配时提示「设备无响应」。")},
        },
        "uidp/commands.md#等待设备回复", "guide.en.md#commands-confirmation-and-periodic-tasks"}, // i18n: ignore
    {FieldHelpTopic::CanSignalDefinitions, "can.signal-definitions", QT_TR_NOOP("DBC 与 CAN 信号"),
        QT_TR_NOOP("在 CAN 卡选择 DBC 后打开「可视化编辑…」，选报文和信号，用样例数据试解析。"),
        {
            {QT_TR_NOOP("内联信号示例，十六进制 ID 102"), "102 EngSpeed : 16|16@1+ (1,0) [0|8000] \"rpm\""},
        },
        {
            {QT_TR_NOOP("字段名"), QT_TR_NOOP("接收绑定用报文名和信号名，例如 IO.B4b4。发送选择报文后填写信号名。")},
            {QT_TR_NOOP("DBC 路径"), QT_TR_NOOP("相对路径以工程文件所在目录为准。导出时会复制已引用的 DBC。")},
        },
        "uidp/can.md#信号键与-dbc", "tutorials/can-bit-map.en.md"}, // i18n: ignore
    {FieldHelpTopic::CanTiming, "can.timing", QT_TR_NOOP("采样点与自定义位时序"),
        QT_TR_NOOP("先选实际适配器型号和波特率。ZLG 支持的型号可在「时序」查看实际采样点，再用「计算」选择并回填。"),
        {
            {QT_TR_NOOP("USBCAN-I/II 的 500 kbit/s、87.5% 参数"), "00,1C"},
        },
        {
            {QT_TR_NOOP("型号须一致"), QT_TR_NOOP("E-U 和 CAN FD 型号按实际型号计算。填了自定义值就优先使用它，清空可恢复下拉框设置。")},
            {QT_TR_NOOP("作为默认值保存"), QT_TR_NOOP("运行时「应用到卡片」用于当次连接。要保存默认时序，在设计器的连接卡属性里填写。")},
        },
        "uidp/can.md#zlg-采样点与自定义位时序"}, // i18n: ignore
    {FieldHelpTopic::CanMultiFrame, "can.multiframe", QT_TR_NOOP("CAN 多帧传输"),
        QT_TR_NOOP("J1939 和 GB/T 27930 支持 BAM 和 RTS/CTS。ISO-TP 支持经典 CAN 和 CAN FD 上的 UDS 等应用数据。"),
        {
            {QT_TR_NOOP("充电机节点地址"), "56"},
            {QT_TR_NOOP("BMS 节点地址"), "F4"},
            {QT_TR_NOOP("ISO-TP 通道配对"), "7E0:7E8"},
        },
        {
            {QT_TR_NOOP("旁路监听"), QT_TR_NOOP("J1939 和 GB/T 27930 的本地地址留空、ISO-TP 选择仅监听或适配器启用只听时，接收多帧报文不发送流控。")},
            {QT_TR_NOOP("接收端握手"), QT_TR_NOOP("J1939 和 GB/T 27930 按本地地址回应 RTS。ISO-TP 诊断仪对配对响应 ID 回流控，模拟节点对配对请求 ID 回流控。")},
        },
        "uidp/can.md#can-multiframe"},
    {FieldHelpTopic::CanMultichannel, "can.multichannel", QT_TR_NOOP("CAN 多通道"),
        QT_TR_NOOP("在一张 CAN 卡片上配置多个通道。绑定和发送可按 CAN0、CAN1 等子通道独立选路。"),
        {
            {QT_TR_NOOP("共享虚拟总线"), "vcan0"},
        },
        {
            {QT_TR_NOOP("继承卡片参数"), QT_TR_NOOP("通道参数留空时使用卡片默认值。运行时的通道修改仅用于本次运行。")},
            {QT_TR_NOOP("观察全部通道"), QT_TR_NOOP("报文监视的来源子通道留空时，显示所选卡片的全部通道。")},
        },
        "uidp/can.md#can-multichannel"},
    {FieldHelpTopic::CanReceiveFilter, "can.receive-filter", QT_TR_NOOP("CAN 接收过滤"),
        QT_TR_NOOP("留空接收全部。填写十六进制 ID 或连续范围时，只有匹配的帧进入绑定和反馈缓存。"),
        {
            {QT_TR_NOOP("一段标准 ID 和一个扩展 ID"), "100-1FF, 18FF0A01"},
        },
        {
            {QT_TR_NOOP("区分标准与扩展帧"), QT_TR_NOOP("123 匹配标准帧，00000123 用八位写法匹配数值相同的扩展帧。")},
            {QT_TR_NOOP("只筛表格"), QT_TR_NOOP("只想缩小监视表的显示时，使用监视器自己的筛选。连接卡过滤修改后需要重连。")},
        },
        "uidp/can.md#发送与监视"}, // i18n: ignore
    {FieldHelpTopic::DataRouting, "data.routing", QT_TR_NOOP("连接与子通道"),
        QT_TR_NOOP("来源连接决定从哪张卡取数，发送连接决定往哪张卡发命令。"),
        {},
        {
            {QT_TR_NOOP("同一卡连接多台设备"), QT_TR_NOOP("TCP 和 UDP 可按地址及端口选子通道，MQTT 按主题选。TCP 多设备卡请选择具体目标。")},
            {QT_TR_NOOP("自动与广播"), QT_TR_NOOP("有唯一匹配连接时可自动选用。有多个匹配项时请选择来源或目标，需要全发时明确选择广播。")},
        },
        "uidp/data.md#连接与子通道", "guide.en.md#connections-and-routing"}, // i18n: ignore
    {FieldHelpTopic::CanMonitorModes, "can.monitor-modes", QT_TR_NOOP("报文监视模式"),
        QT_TR_NOOP("要看发生顺序，选「滚动日志」。要看每个 ID 最新的内容和周期，选「按 ID 汇总」。"),
        {},
        {
            {QT_TR_NOOP("关闭跟随查看旧报文"), QT_TR_NOOP("选「滚动日志」，取消勾选「自动滚动」，再向上翻阅。即使收到新帧并超过显示行数，当前阅读位置仍会保留，后台继续接收。重新勾选「自动滚动」即可跳回最新报文。")},
            {QT_TR_NOOP("筛选与导出"), QT_TR_NOOP("即使正在回看旧报文，手动导出 CSV 也会按当前筛选条件导出最新保留的记录。仅改变显示筛选时，自动保存继续记录所选连接。")},
            {QT_TR_NOOP("自动保存"), QT_TR_NOOP("先选保存目录，再按「每文件行数」分段保存。断开或停止时会保存剩下的报文。")},
        },
        "guide.zh.md#can-监控与自动滚动", "guide.en.md#can-monitor-and-auto-scroll"}, // i18n: ignore
    {FieldHelpTopic::TcpTargets, "tcp.targets", QT_TR_NOOP("一张 TCP 卡连接多台设备"),
        QT_TR_NOOP("默认模式选「客户端」，打开「目标设备」填地址和端口。同端口的多台设备可用「批量填地址」。"),
        {},
        {
            {QT_TR_NOOP("在运行时改址"), QT_TR_NOOP("预览或桌面导出应用中，点「连接管理」，选中已断开的设备，再点「修改地址」。修改本次运行有效。")},
            {QT_TR_NOOP("收发绑定"), QT_TR_NOOP("给控件选择这张卡的具体设备子通道。运行时改址后，绑定继续跟随原设备条目。")},
        },
        "uidp/connections.md#一张-tcp-卡连接多台设备", "guide.en.md#connect-multiple-devices-with-one-tcp-card"}, // i18n: ignore
    {FieldHelpTopic::TimingChart, "chart.timing", QT_TR_NOOP("数字时序图"),
        QT_TR_NOOP("把时序图的「绑定方式」设为「逐路绑定」，用「当前编辑通道」逐路选择信号或工程数据点。"),
        {},
        {
            {QT_TR_NOOP("实时与回放"), QT_TR_NOOP("运行时可以选择时间窗、导入时序文件或开启记录。看完文件后，点「回到实时」。")},
        },
        "uidp/electronics.md#共享位定义与复合反馈"}, // i18n: ignore
    {FieldHelpTopic::DataRecording, "data.recording", QT_TR_NOOP("用表格记录数据"),
        QT_TR_NOOP("需要查看历史值时，把数据表格设为「逐行记录」，再设置记录来源和记录列。"),
        {},
        {
            {QT_TR_NOOP("选择记录来源"), QT_TR_NOOP("按收到的报文记录可直接选字段。多个设备的值可以先存为工程数据点，再放到同一行记录。")},
            {QT_TR_NOOP("检查与导出"), QT_TR_NOOP("在预览确认表格新增行后，再用表格工具栏导出 CSV。")},
        },
        "uidp/data.md#数据表格"}, // i18n: ignore
    {FieldHelpTopic::IndustrialInputContract, "industrial.contract", QT_TR_NOOP("动态控件状态码与输入契约"),
        QT_TR_NOOP("每个动态控件在「接收与绑定」上方都会说明期望的数值含义。设备协议编码与默认状态码不一致时，可直接配置「状态码映射」或位偏移/有效电平。"),
        {
            {QT_TR_NOOP("状态码映射条件示例（十进制 / 十六进制 / 区间 / 掩码）"), "0x10, 10..15, &0x80, CHARGING, *"},
            {QT_TR_NOOP("通过转换表达式提取状态字中的单一位"), "(value >> 2) & 1"},
        },
        {
            {QT_TR_NOOP("状态码映射"), QT_TR_NOOP("按顺序匹配第一条命中的规则，可将任意设备数值、区间或 PLC 位掩码映射到内置姿态 0..N，也可自定义显示文字与颜色。")},
            {QT_TR_NOOP("位偏移与有效电平"), QT_TR_NOOP("四门状态、三色灯、数码管、GPIO 与 I2C 地址支持先右移位偏移、可选忽略高位、并支持低电平有效取反。")},
            {QT_TR_NOOP("多点绑定"), QT_TR_NOOP("直流电源面板与 BMS 电芯电压矩阵可将「数据来源」切为「工程数据点」，直接绑定独立的 Modbus、CAN 或 S7 数据点。")},
        },
        "uidp/industrial.md#状态和专有选项"}, // i18n: ignore
};
// clang-format on

QDialog *showHelp(const HelpContent &content, QWidget *parent)
{
    const auto title = tr(content.title);
    auto *dialog = new AppDialog(title, parent);
    dialog->setObjectName(QStringLiteral("fieldHelpDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("帮助：%1").arg(title));
    auto *layout = dialog->viewLayout();
    auto *scroll = new FluentQt::ScrollArea(dialog);
    scroll->setObjectName(QStringLiteral("fieldHelpScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->enableTransparentBackground();
    auto *body = new QWidget(scroll);
    auto *items = new QVBoxLayout(body);
    items->setContentsMargins(0, 0, 8, 0);
    items->setSpacing(12);
    const auto paragraph = [](const QString &text, QWidget *parent) {
        auto *label = new FluentQt::BodyLabel(text, parent);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        label->setMinimumWidth(0);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        return label;
    };
    items->addWidget(paragraph(tr(content.introduction), body));
    for (int i = 0; i < content.examples.size(); ++i) {
        const HelpText &example = content.examples.at(i);
        const auto exampleTitle = tr(example.title);
        const auto text = QString::fromLatin1(example.body);
        auto *card = new FluentQt::SimpleCardWidget(body);
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(12, 10, 12, 12);
        auto *header = new QHBoxLayout;
        header->addWidget(paragraph(exampleTitle, card), 1);
        auto *copy = new FluentQt::PushButton(tr("复制示例"), card);
        copy->setAutoDefault(false);
        copy->setObjectName(QStringLiteral("fieldHelpCopy%1").arg(i));
        copy->setAccessibleName(tr("复制示例：%1").arg(exampleTitle));
        header->addWidget(copy);
        cardLayout->addLayout(header);
        auto *code = new FluentQt::PlainTextEdit(card);
        code->setObjectName(QStringLiteral("fieldHelpExample%1").arg(i));
        code->setAccessibleName(exampleTitle);
        code->setReadOnly(true);
        code->setLineWrapMode(QPlainTextEdit::NoWrap);
        code->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        code->setPlainText(text);
        code->setFixedHeight(code->blockCount() * code->fontMetrics().lineSpacing() + 36);
        cardLayout->addWidget(code);
        QObject::connect(copy, &QPushButton::clicked, dialog, [copy, text]() {
            QGuiApplication::clipboard()->setText(text);
            copy->setText(tr("已复制"));
            QTimer::singleShot(1500, copy, [copy]() { copy->setText(tr("复制示例")); });
        });
        items->addWidget(card);
    }
    for (const HelpText &detail : content.details) {
        auto *heading = new FluentQt::StrongBodyLabel(tr(detail.title), body);
        heading->setWordWrap(true);
        items->addWidget(heading);
        items->addWidget(paragraph(tr(detail.body), body));
    }
    items->addStretch();
    scroll->setWidget(body);
    layout->addWidget(scroll, 1);
    const bool english = language() == kLanguageEnglish;
    const auto *reference = english && content.englishReference ? content.englishReference : content.reference;
    const auto url = documentationUrl(QString::fromUtf8(reference));
    auto *learnMore = new FluentQt::HyperlinkButton(url.toString(),
        english && !content.englishReference ? tr("在线详情（中文）") : tr("在线详情"), dialog);
    learnMore->setAutoDefault(false);
    layout->addWidget(learnMore, 0, Qt::AlignLeft);
    dialog->hideCancelButton();
    auto *close = dialog->yesButton();
    close->setText(tr("关闭"));
    close->setObjectName(QStringLiteral("fieldHelpClose"));
    close->setDefault(true);
    dialog->setPreferredSize(QSize(620, 640));
    dialog->open();
    // Short help topics fit their text; longer topics retain the scrollable height cap.
    dialog->widget()->layout()->activate();
    const int chrome = dialog->widget()->height() - scroll->height() + 2 * scroll->frameWidth();
    const int bodyHeight = items->totalHeightForWidth(scroll->viewport()->width());
    dialog->setPreferredSize(QSize(620, qMin(640, chrome + bodyHeight)));
    return dialog;
}

} // namespace

std::optional<FieldHelpTopic> fieldHelpTopic(QStringView key)
{
    for (const auto &entry : topics) {
        if (key == QLatin1String(entry.key)) {
            return entry.topic;
        }
    }
    return std::nullopt;
}

QToolButton *createFieldHelpButton(FieldHelpTopic topic, QWidget *parent)
{
    const HelpContent *content = nullptr;
    for (const auto &entry : topics) {
        if (entry.topic == topic) {
            content = &entry;
            break;
        }
    }
    Q_ASSERT(content);
    auto *button = new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Info), parent);
    button->setIconSize(QSize(16, 16));
    const QString style = QStringLiteral("QToolButton { padding: 0px; min-width: 0px; min-height: 0px; }");
    FluentQt::FluentStyleSheet::setCustomStyleSheet(button, style, style);
    button->setFixedSize(24, 24);
    const auto name = tr("查看%1的帮助").arg(tr(content->title));
    button->setAccessibleName(name);
    fluentToolTip(button, name);
    // The window owns the help, so rebuilding the property panel cannot leave a dangling callback.
    QObject::connect(button, &QToolButton::clicked, button,
                     [button, content]() { showHelp(*content, visibleWindow(button)); });
    return button;
}

QDialog *showUserGuide(QWidget *parent, std::function<void(const QString &)> openExample)
{
    const auto id = QStringLiteral("userGuideDialog");
    if (parent) {
        if (auto *existing = parent->findChild<AppDialog *>(id))
            return existing;
    }

    const auto title = tr("使用帮助");
    auto *dialog = new AppDialog(title, parent);
    dialog->setObjectName(id);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setPreferredSize(QSize(1030, 720));
    dialog->hideCancelButton();
    dialog->yesButton()->setText(tr("关闭"));

    auto *splitter = new QSplitter(Qt::Horizontal, dialog);
    splitter->setChildrenCollapsible(false);
    auto *tree = new FluentQt::TreeWidget(splitter);
    tree->setObjectName(QStringLiteral("userGuideTopics"));
    tree->setAccessibleName(tr("帮助目录"));
    tree->setHeaderHidden(true);
    tree->setUniformRowHeights(true);
    tree->setMinimumWidth(160);
    auto *book = new FluentQt::TextBrowser(splitter);
    book->setObjectName(QStringLiteral("userGuideDocument"));
    book->setAccessibleName(title);
    book->setOpenLinks(false);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({235, 700});
    dialog->viewLayout()->addWidget(splitter, 1);

    QObject::connect(tree, &QTreeWidget::currentItemChanged, book, [book](const QTreeWidgetItem *item) {
        if (!item || !item->data(0, GuideUrlRole).isValid())
            return;
        book->setMarkdown(item->data(0, GuideMarkdownRole).toString());
        book->document()->setDocumentMargin(12);
        book->document()->setBaseUrl(item->data(0, GuideUrlRole).toUrl().adjusted(QUrl::RemoveFragment));
        book->moveCursor(QTextCursor::Start);
    });
    const bool english = language() == kLanguageEnglish;
    const auto initialPage = populateGuideTree(tree, english);
    if (initialPage) {
        selectGuideItem(tree, initialPage);
    } else {
        const auto url = documentationUrl(guidePath(english));
        book->setHtml(QStringLiteral("<a href=\"%1\">%2</a>").arg(url.toString(), tr("在线详情")));
    }
    QObject::connect(book, &QTextBrowser::anchorClicked, dialog, [book, tree, dialog, openExample](const QUrl &link) {
        if (!book->isEnabled())
            return;
        const auto base = book->document()->baseUrl();
        const auto url = base.resolved(link);
        auto *item = guideItem(tree, url);
        const bool otherEnglish = base == documentationUrl(guidePath(false)) ||
                                  base == documentationUrl(guidePath(false, true));
        const auto page = url.adjusted(QUrl::RemoveFragment);
        if (!item && (page == documentationUrl(guidePath(otherEnglish)) ||
                      page == documentationUrl(guidePath(otherEnglish, true)))) {
            const auto first = populateGuideTree(tree, otherEnglish);
            item = guideItem(tree, url);
            if (!item)
                item = first;
        }
        if (item) {
            selectGuideItem(tree, item);
            return;
        }
        const auto local = openExample ? packagedExample(url) : QString();
        if (!local.isEmpty()) {
            book->setEnabled(false);
            QObject::connect(dialog, &QDialog::finished, dialog, [openExample, local] { openExample(local); });
            dialog->reject();
            return;
        }
        if (url.scheme() == QLatin1String("https"))
            QDesktopServices::openUrl(url);
    });
    dialog->open();
    return dialog;
}

} // namespace fhmi
