#pragma once

#include "CollapsibleBlock.h"

// display/where 工具执行折叠块：lite-harness ToolBlock 的同款形态
// （同作者同栈，ChatMsgEdit/MessageBubble 同一移植先例，折叠骨架在
// CollapsibleBlock）——
//   头部（toolHeader）：等宽工具名徽标（toolTag）+ 中文完成词条（toolTitle：
//   已表演/已查询）+ 成败字形体 ✓（toolOutcome）+ 关键参数（toolCommand，
//   单行，where 无参数则不占位）+ 折叠箭头（toolArrow，FluIconUtils
//   字形，展开/收起自动切换）；
//   内容区（toolOutput）：工具产生的文本——where 是位置注记全文
//   （模型下一轮读到的就是它，用户展开即见）；display 没有数据结果，放执行
//   语义说明而不是编造数值。
// 点击头部任意位置切换展开（键盘 Space/Enter 等价），160px 限高内内部滚动；
// 三套主题样式在 stylesheet/<theme>/ToolCallChip.qss，主题联动由基类的
// onThemeChanged 收口（QSS 重挂 + 箭头字形重刷）。
class ToolCallChip : public CollapsibleBlock
{
    Q_OBJECT

public:
    // `toolName` 是调用块里的协议名（"display" / "where"），刻意不翻；
    // `argument` 是模型写的动作名（where 为空则头部不占参数位）；
    // `resultText` 是工具产生的文本（where 的位置注记；display 传空
    // 走执行语义说明）。
    explicit ToolCallChip(const QString &toolName, const QString &argument,
                          const QString &resultText, QWidget *parent = nullptr);

protected:
    void refreshIcons() override; // 箭头方向（ChevronDown/Up 字形，随主题着色）

private:
    QString m_argument; // 关键参数原文（头部单行展示；where 无参数则隐藏）
};
