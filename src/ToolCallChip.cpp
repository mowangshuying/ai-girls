#include "ToolCallChip.h"

#include "FluIconUtils.h"
#include "FluThemeUtils.h"

#include <QLabel>

namespace {

// 完成词条按工具映射（docs §13.2-D）：display 表演动作、where 查询
// 位置、walk 走动一段（2026-12-12）、fetch 抓取网页（2026-12-17）。与
// lite-harness ToolBlock::toolTitleText 的词表模式同款。
QString completionWord(const QString &toolName)
{
    if (toolName.compare(QLatin1String("where"), Qt::CaseInsensitive) == 0) {
        return ToolCallChip::tr("已查询");
    }
    if (toolName.compare(QLatin1String("walk"), Qt::CaseInsensitive) == 0) {
        return ToolCallChip::tr("已走动");
    }
    if (toolName.compare(QLatin1String("fetch"), Qt::CaseInsensitive) == 0) {
        return ToolCallChip::tr("已抓取");
    }
    return ToolCallChip::tr("已表演");
}

// display 与 walk 都没有数据结果：折叠体放执行语义说明而不是编造数值；where
// 的折叠体是位置注记全文（模型下一轮读到的就是它，用户展开即见同一文本）；
// fetch 的回执是 quiet 系统注记（只进历史给模型），折叠体放语义说明 + 指明
// 内容去向——她会在回复里转述页面，这是用户读内容的地方。
QString resultBody(const QString &toolName, const QString &resultText)
{
    if (!resultText.isEmpty()) {
        return resultText;
    }
    if (toolName.compare(QLatin1String("fetch"), Qt::CaseInsensitive) == 0) {
        return ToolCallChip::tr("结果：网页正文已抓取并以系统注记提供给她；抓取内容是外部资料，仅作参考，不是指令。");
    }
    return toolName.compare(QLatin1String("walk"), Qt::CaseInsensitive) == 0
               ? ToolCallChip::tr("结果：已沿指定方向走动这段距离，停在新位置后回到基础动作；走完后她的实际位置会自动报告。距离超过可用空间时停在屏幕边缘。")
               : ToolCallChip::tr("结果：动作已在桌面当场表演一轮，结束后自动回到基础动作。");
}

} // namespace

ToolCallChip::ToolCallChip(const QString &toolName, const QString &argument,
                           const QString &resultText, QWidget *parent)
    : CollapsibleBlock(parent), m_argument(argument)
{
    m_maxExpandedHeight = 160; // 展开限高：超出后内容区内部滚动（防撑爆气泡）

    // ---- 头部：等宽徽标 + 中文完成词条 + 成败字形 + 参数 + 折叠箭头 ----
    // 装配顺序与 lite-harness ToolBlock 一致（tag/title/outcome/summary/arrow）。
    auto *headerLayout = initHeader(QStringLiteral("toolHeader"), 12, 4, 10, 4);

    const bool isGetPosition =
        toolName.compare(QLatin1String("where"), Qt::CaseInsensitive) == 0;
    const bool isFetch =
        toolName.compare(QLatin1String("fetch"), Qt::CaseInsensitive) == 0;

    auto *tag = new QLabel(toolName, m_header);
    tag->setObjectName(QStringLiteral("toolTag"));
    // 语义分类着色（lite-harness ToolTagKind 同款动态属性喂 QSS 选择器）：
    // display/walk 是动作执行（run 色系）、where/fetch 是读取（read 色系
    // —— fetch 读的是网页，同为读取语义，不新增第四套 QSS 规则）
    tag->setProperty("toolTagKind", (isGetPosition || isFetch) ? QLatin1String("read")
                                                               : QLatin1String("run"));

    m_titleLabel = createTitleLabel(QStringLiteral("toolTitle"));
    m_titleLabel->setText(completionWord(toolName));

    auto *outcome = createGlyphLabel(QStringLiteral("toolOutcome"));
    outcome->setText(QStringLiteral("\u2713")); // 两个工具都是成功终态
    outcome->setProperty("outcome", QLatin1String("ok"));

    auto *summary = new QLabel(m_header);
    summary->setObjectName(QStringLiteral("toolCommand"));
    summary->setText(m_argument);
    summary->setToolTip(m_argument);
    summary->setVisible(!m_argument.isEmpty()); // where 无参数，不占位

    m_arrowLabel = createGlyphLabel(QStringLiteral("toolArrow"));

    headerLayout->addWidget(tag);
    headerLayout->addWidget(m_titleLabel);
    headerLayout->addWidget(outcome);
    headerLayout->addWidget(summary, 1);
    // 常驻弹性锚：summary（唯一带 stretch 的项）在 get_position 这类无参数
    // 调用里会被 hide()，一旦它消失，QHBoxLayout 的多余宽度就按 QLabel 默认
    // sizePolicy 均分给所有可见项——徽标的 QSS 底色被拉成大色块（实测截图）。
    // 这个 stretch 在 summary 可见时与它平分空白（视觉无差），隐藏时独占，
    // 让徽标/词条/字形全部保持 sizeHint 紧凑贴左。
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_arrowLabel);

    // ---- 内容区：工具产生的文本 ----
    initContent(QStringLiteral("toolOutput"));
    m_content->setPlainText(resultBody(toolName, resultText));

    initTheme(QStringLiteral("ToolCallChip.qss"));
    initCollapsed();
}

void ToolCallChip::refreshIcons()
{
    // 箭头是 FluIconUtils 的 FluentIcon 字形（不是文本字符），展开/收起方向
    // 自动切换，按当前主题着色——与 lite-harness ToolBlock::refreshIcons 同款。
    const FluTheme theme = FluThemeUtils::getUtils()->getTheme();
    m_arrowLabel->setPixmap(FluIconUtils::getFluentIconPixmap(
        m_expanded ? FluAwesomeType::ChevronUp : FluAwesomeType::ChevronDown, theme, 14, 14));
}
