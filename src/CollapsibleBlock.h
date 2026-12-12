#pragma once

#include <FluWidget.h>
#include <QTextBrowser>

class QLabel;
class QHBoxLayout;
class QPropertyAnimation;
class QEvent;
class QResizeEvent;

// 可折叠块基类：自 lite-harness 的 CollapsibleBlock 移植（同作者同栈，
// ChatMsgEdit 与 MessageBubble 同一移植先例），裁去了本应用用不到的两件事——
// live 圆点轮播（display/get_position 都是收口即终态的卡，没有进行态）与字号
// 缩放（UiScale，ai-girls 没有字号缩放系统，headerHeight/glyphSize 直接取常量）。
//
// 结构：不透明头部（手动几何、点击切换）+ 内容区，内容以 stackUnder 叠在头部
// 之下，展开时从头部背后滑出（头部底色负责遮挡）。内容区是 QTextBrowser
// （initContent），尺寸固定为 min(自然高度, 上限)，动画期间仅平移不重排。
// 动画机制与 FluExpander 同源：QPropertyAnimation 驱动 "contentHeight" 属性
// （300ms OutCubic），setContentHeight 内同步向上遍历父链逐帧 resize（直到
// window 或滚动区 viewport 为止）。
//
// 主题装配在子类构造尾部的显式 initTheme() 调用（基类构造期绝不调虚函数——
// 彼时派生成员尚未赋值）。本移植把 lite-harness 的 ThemeAware::bind 收口成
// onThemeChanged() 覆写：FluWidget 基类构造已连 themeChanged，本类只记 QSS
// 文件名、重挂样式并刷箭头。
class CollapsibleBlock : public FluWidget
{
    Q_OBJECT
    Q_PROPERTY(int contentHeight READ contentHeight WRITE setContentHeight)

public:
    ~CollapsibleBlock() override;

    void setExpanded(bool expanded);
    bool isExpanded() const { return m_expanded; }

    int contentHeight() const { return m_contentHeight; }
    void setContentHeight(int h);

signals:
    void expandedChanged(bool expanded);
    // 内容区高度随动画进度变化，供外部（气泡/会话页）跟随刷新布局
    void sizeChanged();

public slots:
    // FluWidget 基类在 themeChanged 时调用：重挂本类 QSS 并刷新箭头字形。
    // lite-harness 的 ThemeAware::bind 在这里被收口成同一个义务。
    void onThemeChanged() override;

protected:
    explicit CollapsibleBlock(QWidget *parent = nullptr);

    // ---- 构造装配管线（子类构造函数按序调用）----

    // 头部容器：固定高 32、手型光标、键盘可达（StrongFocus + Space/Enter 等价
    // 点击）、不透明底色由 QSS 决定；返回其 QHBoxLayout（spacing 8），子类
    // 自行 addWidget 各标签
    QHBoxLayout *initHeader(const QString &objectName,
                            int left, int top, int right, int bottom);
    // 16x16 居中字形体标签（图标/箭头），父挂头部；具体内容与着色由子类决定
    QLabel *createGlyphLabel(const QString &objectName);
    // 标题标签（宽度自适应，文本由子类设置）
    QLabel *createTitleLabel(const QString &objectName);
    // 内容区（文本形态）：QTextBrowser，NoFrame / 外链可开 / 横条恒关 / 竖条
    // 按需 / 按控件宽折行；stackUnder 到头部之下；同时安装头部点击过滤与内容
    // 延迟测量
    void initContent(const QString &objectName);
    // 主题装配：记下 QSS 文件名并立即首刷（重挂 QSS + 刷箭头）。必须在子类
    // 构造尾部调用（派生成员已全部就绪，虚派发安全）
    void initTheme(const QString &qssFileName);
    // 默认折叠：内容直接隐藏，避免单行文字透出头部半透明 border 沁出
    void initCollapsed();

    // ---- 子类钩子 ----
    virtual void refreshIcons() = 0; // 箭头方向 / 专属图标着色
    // 展开高度上限：默认 m_maxExpandedHeight（子类覆写可做差异化限高策略）
    virtual int expandedHeightCap() const;
    // 头部点击路径（程序化切换走 setExpanded 不经过此）：默认直接切换
    virtual void toggleExpanded();
    // resizeEvent 中头部/内容几何随块宽定位后的钩子（ToolBlock 重排参数省略）
    virtual void onGeometryApplied() {}
    // 内容自然高度测量并应用到当前展开状态（QTextBrowser 文档布局）
    virtual void measureContent();
    // 延迟一帧测量（等布局稳定后宽度确定）
    virtual void scheduleMeasure();

    // ---- 折叠动画公共骨架：300ms OutCubic，动画中禁止重测 ----
    QPropertyAnimation *ensureHeightAnimation();
    void startHeightAnimation(int target);

    // ---- 共享部件与状态 ----
    QWidget *m_header = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_arrowLabel = nullptr;
    QTextBrowser *m_content = nullptr; // 文本形态内容，尺寸固定为
                                       // min(自然高度, 上限)，动画期间仅 move 滑出
    QWidget *m_contentArea = nullptr;  // 内容区通用指针（滑动几何/可见性/遮挡动画只操作它）

    int m_maxExpandedHeight = 0; // 常规展开限高（子类构造期赋各自常量）
    bool m_expanded = false;
    bool m_animating = false;    // 动画进行中：禁止 resizeEvent 重新测量
    int m_contentHeight = 0;     // 当前内容可见高度（0=完全折叠），动画驱动属性
    int m_fullContentHeight = 0; // 展开时完整高度（测量所得）
    QPropertyAnimation *m_anim = nullptr;

    static constexpr int kHeaderHeight = 32;  // 头部固定高基值
    int headerHeight() const { return kHeaderHeight; }
    static constexpr int kVerticalChrome = 8; // 内容区 QSS 上下 padding 合 4px
    static constexpr int kGlyphSize = 16;     // 图标/箭头字形体边长
    static constexpr int kHeaderSpacing = 8;  // 头部各件之间的布局间距

private:
    QString m_qssFileName; // initTheme 记下，onThemeChanged 重挂用
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void startExpandAnimation();
    int scrollbarExtentWidth() const;
    // 内容区通用挪接：stackUnder 头部之下 + 块最小高度 + 头部点击过滤
    void attachContentArea(QWidget *area);
};
